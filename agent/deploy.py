"""Vertex AI Agent Engine 部署與版本管理腳本。

提供 QKMJ AI Agent (`QK_Agent`) 的建立、原地更新 (idempotent update)、
舊版本自動清理與離線預覽 (`--dry-run`) 功能。
"""

from __future__ import annotations

import argparse
from collections.abc import AsyncIterator, Iterator, Sequence
from dataclasses import dataclass
import json
import os
import re
import subprocess
import sys
from typing import Any, Optional

# 將專案根目錄加入 sys.path，確保以 `python agent/deploy.py` 或 `python -m agent.deploy` 執行皆可匯入 agent 套件
SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
PROJECT_DIR = os.path.dirname(SCRIPT_DIR)
if PROJECT_DIR not in sys.path:
    sys.path.insert(0, PROJECT_DIR)

try:
    import vertexai
    try:
        from vertexai.agent_engines import AdkApp as _BaseAdkApp
    except ImportError:
        from vertexai.preview.reasoning_engines import AdkApp as _BaseAdkApp
except ImportError:
    vertexai = None  # type: ignore[assignment]
    _BaseAdkApp = None  # type: ignore[assignment,misc]

DEFAULT_LOCATION = "us-central1"
DEFAULT_KEEP_COUNT = 3
DEFAULT_AGENT_NAME = "QK_Agent"
DRY_RUN_PROJECT_PLACEHOLDER = "<GCP_PROJECT_ID>"
DRY_RUN_BUCKET_PLACEHOLDER = "gs://<GCS_STAGING_BUCKET>"

# 部署至遠端 Agent Engine 時應排除的純測試套件名稱
TEST_ONLY_PACKAGES = frozenset({
    "pytest",
    "unittest",
})

# 若本地環境已設定以下可選執行期設定，一併傳遞至遠端 Agent Engine 容器
OPTIONAL_AGENT_ENV_VARS = (
    "QK_AGENT_MODEL",
    "QK_THINKING_LEVEL",
    "QK_INCLUDE_THOUGHTS",
    "QK_AGENT_TEMPERATURE",
    "QK_MAX_OUTPUT_TOKENS",
    "QK_COMPACTION_INTERVAL",
    "QK_COMPACTION_OVERLAP",
)

# 允許於 --dry-run 離線環境退回使用 agent metadata 的第三方套件前綴
_OPTIONAL_OFFLINE_MODULES = ("google", "vertexai", "pydantic")

_PKG_NAME_RE = re.compile(r"^[A-Za-z0-9._-]+")


class _StubAdkApp:
    """離線環境（未安裝 google-cloud-aiplatform）使用的佔位基底類別。"""

    def __init__(self, *args: Any, **kwargs: Any) -> None:
        raise ImportError(
            "需要安裝 google-cloud-aiplatform[adk,agent_engines] 才能建立 "
            "GlobalAdkApp 並執行遠端部署。"
        )


_RESOLVED_BASE_ADK_APP: type[Any] = (
    _BaseAdkApp if _BaseAdkApp is not None else _StubAdkApp
)


class _GlobalRoutingMixin:
    """強制 Gemini 3 模型透過 Vertex AI `global` 端點路由的 AdkApp 擴充介面。

    保留 `async_create_session`、`query` 與 `stream_query` 操作相容性，
    讓 `qkmjclient/ai_client.c` 可同時透過 `:query` 與 `:streamQuery` 呼叫。
    """

    @staticmethod
    def _configure_global_vertex_env() -> None:
        """設定 Vertex AI 與 Gemini 3 global 路由所需環境變數。"""
        os.environ["GOOGLE_CLOUD_LOCATION"] = "global"
        os.environ["GOOGLE_GENAI_USE_VERTEXAI"] = "TRUE"

    def set_up(self) -> None:
        """遠端容器啟動初始化並切換至 Vertex AI global 端點。"""
        if vertexai is not None and hasattr(vertexai, "init"):
            vertexai.init()
        parent_set_up = getattr(super(), "set_up", None)
        if callable(parent_set_up):
            parent_set_up()
        self._configure_global_vertex_env()

    def query(self, *args: Any, **kwargs: Any) -> Any:
        """同步單次查詢介面（對應 qkmjclient `:query` 呼叫）。"""
        self._configure_global_vertex_env()
        parent_query = getattr(super(), "query", None)
        if callable(parent_query):
            return parent_query(*args, **kwargs)
        # 若新版 AdkApp 移除同步 query，改由 stream_query 彙整結果維持相容性
        events = list(self.stream_query(*args, **kwargs))
        return events[-1] if len(events) == 1 else events

    def stream_query(self, *args: Any, **kwargs: Any) -> Iterator[Any]:
        """同步串流查詢介面（對應 qkmjclient `:streamQuery` 呼叫）。"""
        self._configure_global_vertex_env()
        yield from super().stream_query(*args, **kwargs)

    async def async_stream_query(
        self, *args: Any, **kwargs: Any
    ) -> AsyncIterator[Any]:
        """非同步串流查詢介面，確保 Gemini 3 global 路由環境變數一致。"""
        self._configure_global_vertex_env()
        async for event in super().async_stream_query(*args, **kwargs):
            yield event

    def register_operations(self) -> dict[str, list[str]]:
        """確保註冊 `query` 與父類別所有操作，維持 qkmjclient 介面相容。"""
        parent_register = getattr(super(), "register_operations", None)
        if callable(parent_register):
            operations = {
                mode: list(methods)
                for mode, methods in parent_register().items()
            }
        else:
            operations = {
                "": [],
                "async": ["async_create_session"],
                "stream": ["stream_query"],
            }
        sync_ops = operations.setdefault("", [])
        if "query" not in sync_ops:
            sync_ops.append("query")
        return operations


class GlobalAdkApp(_GlobalRoutingMixin, _RESOLVED_BASE_ADK_APP):
    """包裝 QKMJ ADK Agent 以部署至 Vertex AI Agent Engine 的應用類別。"""


@dataclass(frozen=True)
class DeploymentConfig:
    """Agent Engine 部署計畫設定。"""

    project_id: str
    location: str
    staging_bucket: str
    display_name: str
    description: str
    requirements: list[str]
    extra_packages: list[str]
    env_vars: dict[str, str]
    resource_name: Optional[str] = None
    keep_count: int = DEFAULT_KEEP_COUNT
    dry_run: bool = False

    def to_plan_dict(self) -> dict[str, Any]:
        """轉換為易於檢視與記錄的部署計畫字典。"""
        return {
            "mode": "update" if self.resource_name else "create",
            "dry_run": self.dry_run,
            "project_id": self.project_id,
            "location": self.location,
            "staging_bucket": self.staging_bucket,
            "resource_name": self.resource_name,
            "display_name": self.display_name,
            "description": self.description,
            "extra_packages": list(self.extra_packages),
            "requirements": list(self.requirements),
            "env_vars": dict(self.env_vars),
            "keep_count": self.keep_count,
        }


def resolve_git_hash() -> str:
    """解析目前版本之 Git 短雜湊。

    優先呼叫 `agent.config.resolve_git_hash()`，若獨立執行或尚未載入該模組，
    則依序退回 `GIT_HASH` 環境變數、`agent.version.GIT_HASH`、`git rev-parse`，
    最後預設回傳 `"unknown"`。
    """
    try:
        from agent.config import resolve_git_hash as config_resolve_git_hash
        return config_resolve_git_hash()
    except ImportError:
        pass

    env_hash = os.environ.get("GIT_HASH", "").strip()
    if env_hash:
        return env_hash

    try:
        from agent.version import GIT_HASH  # type: ignore[import-not-found]
        if GIT_HASH:
            return str(GIT_HASH).strip()
    except ImportError:
        pass

    try:
        result = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=PROJECT_DIR,
            capture_output=True,
            text=True,
            timeout=2,
            check=False,
        )
        if result.returncode == 0 and result.stdout.strip():
            return result.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        pass

    return "unknown"


def _extract_package_name(requirement_line: str) -> str:
    """從單行 pip 相依宣告擷取正規化套件名稱（小寫、不含 extras 與版本限制）。"""
    match = _PKG_NAME_RE.match(requirement_line.strip())
    if not match:
        return ""
    return match.group(0).lower().replace("_", "-")


def _is_test_only_package(requirement_line: str) -> bool:
    """判斷相依套件是否為僅供測試使用的套件（例如 pytest 與其外掛）。"""
    pkg_name = _extract_package_name(requirement_line)
    if not pkg_name:
        return False
    return pkg_name in TEST_ONLY_PACKAGES or pkg_name.startswith("pytest-")


def get_requirements(req_file: Optional[str] = None) -> list[str]:
    """讀取 `agent/requirements.txt`，過濾註解、空白行與純測試套件。"""
    target_file = req_file or os.path.join(SCRIPT_DIR, "requirements.txt")
    if not os.path.exists(target_file):
        return []

    requirements: list[str] = []
    seen: set[str] = set()
    with open(target_file, "r", encoding="utf-8") as handle:
        for raw_line in handle:
            # 去除行尾註解與前後空白
            line = raw_line.split("#", 1)[0].strip()
            if not line:
                continue
            if _is_test_only_package(line):
                continue
            if line not in seen:
                seen.add(line)
                requirements.append(line)

    return requirements


def get_extra_packages() -> list[str]:
    """回傳需打包上傳至遠端 Agent Engine 的本地 `agent` 套件路徑。"""
    try:
        rel_path = os.path.relpath(SCRIPT_DIR, os.getcwd())
    except ValueError:
        return [SCRIPT_DIR]

    if rel_path == "agent":
        return ["agent"]
    if os.path.isdir("agent") and os.path.samefile("agent", SCRIPT_DIR):
        return ["agent"]
    return [SCRIPT_DIR]


def build_env_vars(git_hash: Optional[str] = None) -> dict[str, str]:
    """組裝傳遞至遠端 Agent Engine 容器的環境變數。"""
    resolved_hash = git_hash or resolve_git_hash()
    env_vars: dict[str, str] = {
        "GOOGLE_GENAI_USE_VERTEXAI": "TRUE",
        "GEMINI_MODEL_LOCATION": "global",
        "GIT_HASH": resolved_hash,
    }
    for key in OPTIONAL_AGENT_ENV_VARS:
        value = os.environ.get(key)
        if value is not None and value.strip() != "":
            env_vars[key] = value.strip()
    return env_vars


def resolve_resource_name(
    cli_resource_name: Optional[str],
    project_id: str,
    location: str,
) -> Optional[str]:
    """解析目標 Agent Engine Resource Name，支援完整路徑或短 ID 自動展開。"""
    raw_value = (
        cli_resource_name
        or os.environ.get("AGENT_ENGINE_RESOURCE_NAME")
        or os.environ.get("AI_AGENTENGINE_RESOURCEID")
    )
    if not raw_value:
        return None

    candidate = raw_value.strip()
    if not candidate:
        return None

    if "/" in candidate:
        return candidate

    return f"projects/{project_id}/locations/{location}/reasoningEngines/{candidate}"


def _get_engine_resource_name(engine: Any) -> str:
    """相容新版 vertexai.Client (`api_resource.name`) 與舊版 SDK (`resource_name`)。"""
    api_res = getattr(engine, "api_resource", None)
    if api_res is not None and getattr(api_res, "name", None):
        return str(api_res.name)
    if getattr(engine, "resource_name", None):
        return str(engine.resource_name)
    if getattr(engine, "name", None):
        return str(engine.name)
    return ""


def _get_engine_display_name(engine: Any) -> str:
    """取得 Agent Engine 的顯示名稱（相容新版與舊版 SDK 物件）。"""
    api_res = getattr(engine, "api_resource", None)
    if api_res is not None and getattr(api_res, "display_name", None) is not None:
        return str(api_res.display_name)
    display_name = getattr(engine, "display_name", None)
    return str(display_name) if display_name is not None else ""


def _get_engine_create_time(engine: Any) -> Any:
    """取得 Agent Engine 的建立時間（相容新版與舊版 SDK 物件）。"""
    api_res = getattr(engine, "api_resource", None)
    if api_res is not None and getattr(api_res, "create_time", None) is not None:
        return api_res.create_time
    return getattr(engine, "create_time", None)


def _create_vertex_client(
    project_id: str,
    location: str,
    staging_bucket: str,
) -> Optional[Any]:
    """優先建立新版 `vertexai.Client`，若 SDK 不支援則退回 `vertexai.init()`。"""
    if vertexai is None:
        raise ImportError(
            "找不到 vertexai 套件，請先安裝 google-cloud-aiplatform[adk,agent_engines]。"
        )

    client_cls = getattr(vertexai, "Client", None)
    if callable(client_cls):
        client = client_cls(project=project_id, location=location)
        if hasattr(client, "agent_engines"):
            return client

    # 相容舊版 SDK：退回模組級 vertexai.init() 與 vertexai.agent_engines
    vertexai.init(
        project=project_id,
        location=location,
        staging_bucket=staging_bucket,
    )
    return None


def cleanup_old_agents(
    display_name: str,
    keep_count: int = DEFAULT_KEEP_COUNT,
    client: Optional[Any] = None,
) -> list[str]:
    """列出符合指定 `display_name` 的 Agent Engine，僅保留最新 `keep_count` 個版本。

    Args:
        display_name: 精確比對的 Agent Engine 顯示名稱（例如 `root_agent.name`）。
        keep_count: 保留的最新版本數量（須 >= 0）。
        client: 可選的 `vertexai.Client` 實例；未提供時退回 `vertexai.agent_engines`。

    Returns:
        成功刪除的 Agent Engine resource name 清單。
    """
    if keep_count < 0:
        raise ValueError(f"keep_count 不可小於 0，目前為: {keep_count}")

    print(
        f"\n🧹 Cleaning up old agents for '{display_name}' "
        f"(keeping most recent {keep_count})..."
    )
    deleted: list[str] = []

    try:
        use_client_api = client is not None and hasattr(client, "agent_engines")
        if use_client_api:
            engines = list(client.agent_engines.list())
        else:
            if vertexai is None or not hasattr(vertexai, "agent_engines"):
                raise ImportError("vertexai.agent_engines 無法使用，略過清理流程。")
            engines = list(vertexai.agent_engines.list())

        target_engines = [
            engine
            for engine in engines
            if _get_engine_display_name(engine) == display_name
        ]

        if len(target_engines) <= keep_count:
            print(
                f"Found {len(target_engines)} agent(s) matching '{display_name}'. "
                "No cleanup needed."
            )
            return deleted

        # 依建立時間由新到舊排序（缺少 create_time 者排於最後）
        target_engines.sort(
            key=lambda engine: (
                _get_engine_create_time(engine) is not None,
                _get_engine_create_time(engine) or 0,
            ),
            reverse=True,
        )

        to_delete = target_engines[keep_count:]
        print(
            f"Found {len(target_engines)} agent(s) matching '{display_name}'. "
            f"Deleting {len(to_delete)} old version(s)..."
        )

        for engine in to_delete:
            resource_name = _get_engine_resource_name(engine)
            short_id = resource_name.split("/")[-1] if resource_name else "<unknown>"
            create_time = _get_engine_create_time(engine)
            print(f"Deleting old agent: {short_id} (Created: {create_time})")
            try:
                if use_client_api:
                    client.agent_engines.delete(name=resource_name, force=True)
                else:
                    vertexai.agent_engines.delete(
                        resource_name=resource_name, force=True
                    )
                deleted.append(resource_name)
            except Exception as exc:  # noqa: BLE001 - 單一資源刪除失敗不中斷其餘清理
                print(f"Failed to delete {resource_name}: {exc}")

    except Exception as exc:  # noqa: BLE001 - 清理失敗不影響已完成的部署結果
        print(f"Error during cleanup: {exc}")

    return deleted


def _load_agent_and_metadata(
    dry_run: bool,
    git_hash: str,
) -> tuple[Optional[Any], str, str]:
    """載入 `root_agent` 與其名稱、描述資訊。

    於 `--dry-run` 模式下，若本地尚未安裝第三方 `google-adk`/`pydantic`，
    允許退回讀取 `agent.config` 或預設 metadata；正式部署一律要求完整匯入成功。
    """
    try:
        from agent import root_agent
        return root_agent, str(root_agent.name), str(root_agent.description)
    except ModuleNotFoundError as exc:
        missing_root = (exc.name or "").split(".", 1)[0]
        if not dry_run or missing_root not in _OPTIONAL_OFFLINE_MODULES:
            raise

    # 僅在 --dry-run 且缺少第三方相依套件時使用輕量 metadata 退回機制
    agent_name = DEFAULT_AGENT_NAME
    try:
        from agent.config import load_agent_config
        cfg = load_agent_config()
        agent_name = cfg.agent_name
    except ImportError:
        pass

    description = f"QKMJ Mahjong Agent, My name is Agent Q [{git_hash}]"
    print(
        f"[dry-run] Optional runtime SDK not installed locally; "
        f"using metadata fallback (name={agent_name})."
    )
    return None, agent_name, description


def build_arg_parser() -> argparse.ArgumentParser:
    """建立命令列參數解析器。"""
    parser = argparse.ArgumentParser(
        description="Deploy or update QKMJ QK_Agent on Vertex AI Agent Engine."
    )
    parser.add_argument(
        "--project",
        default=None,
        help="GCP project ID (env: GCP_PROJECT_ID or GOOGLE_CLOUD_PROJECT).",
    )
    parser.add_argument(
        "--location",
        default=None,
        help=(
            "Vertex AI Agent Engine region "
            f"(env: GCP_REGION or GOOGLE_CLOUD_LOCATION; default: {DEFAULT_LOCATION})."
        ),
    )
    parser.add_argument(
        "--staging-bucket",
        default=None,
        help="GCS staging bucket URI gs://... (env: GCS_STAGING_BUCKET).",
    )
    parser.add_argument(
        "--resource-name",
        default=None,
        help=(
            "Existing Agent Engine resource name or ID for idempotent in-place update "
            "(env: AGENT_ENGINE_RESOURCE_NAME or AI_AGENTENGINE_RESOURCEID)."
        ),
    )
    parser.add_argument(
        "--keep-count",
        type=int,
        default=DEFAULT_KEEP_COUNT,
        help=(
            "Number of recent Agent Engine versions to retain during cleanup "
            f"(default: {DEFAULT_KEEP_COUNT})."
        ),
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Print the full deployment plan without making any GCP API calls.",
    )
    return parser


def resolve_deployment_config(
    args: argparse.Namespace,
    display_name: str,
    description: str,
    git_hash: str,
) -> DeploymentConfig:
    """整合 CLI 參數與環境變數，驗證並產生 `DeploymentConfig`。"""
    if args.keep_count < 0:
        raise ValueError(f"--keep-count 不可小於 0，目前為: {args.keep_count}")

    project_id = (
        args.project
        or os.environ.get("GCP_PROJECT_ID")
        or os.environ.get("GOOGLE_CLOUD_PROJECT")
        or ""
    ).strip()
    location = (
        args.location
        or os.environ.get("GCP_REGION")
        or os.environ.get("GOOGLE_CLOUD_LOCATION")
        or DEFAULT_LOCATION
    ).strip()
    staging_bucket = (
        args.staging_bucket
        or os.environ.get("GCS_STAGING_BUCKET")
        or ""
    ).strip()

    if args.dry_run:
        if not project_id:
            project_id = DRY_RUN_PROJECT_PLACEHOLDER
        if not staging_bucket:
            staging_bucket = DRY_RUN_BUCKET_PLACEHOLDER
    else:
        missing: list[str] = []
        if not project_id:
            missing.append(
                "--project (or env GCP_PROJECT_ID / GOOGLE_CLOUD_PROJECT)"
            )
        if not staging_bucket:
            missing.append("--staging-bucket (or env GCS_STAGING_BUCKET)")
        if missing:
            raise ValueError(
                "Missing required deployment configuration: " + "; ".join(missing)
            )

    if not staging_bucket.startswith("gs://"):
        raise ValueError(
            f"Invalid staging bucket '{staging_bucket}': must start with 'gs://'."
        )

    if location == "global":
        print(
            "[WARN] Agent Engine deployment location is set to 'global'; "
            "Vertex AI Agent Engine typically requires a regional location "
            "(e.g., us-central1, asia-east1) while Gemini 3 routing uses global.",
            file=sys.stderr,
        )

    resource_name = resolve_resource_name(
        args.resource_name, project_id=project_id, location=location
    )

    return DeploymentConfig(
        project_id=project_id,
        location=location,
        staging_bucket=staging_bucket,
        display_name=display_name,
        description=description,
        requirements=get_requirements(),
        extra_packages=get_extra_packages(),
        env_vars=build_env_vars(git_hash=git_hash),
        resource_name=resource_name,
        keep_count=args.keep_count,
        dry_run=args.dry_run,
    )


def deploy_agent_engine(
    config: DeploymentConfig,
    root_agent: Any,
) -> tuple[Any, Optional[Any]]:
    """執行建立或原地更新 Vertex AI Agent Engine。

    Returns:
        `(remote_app, client)`，其中 `client` 在舊版 SDK 退回模式時為 `None`。
    """
    adk_app = GlobalAdkApp(
        agent=root_agent,
        enable_tracing=True,
    )
    client = _create_vertex_client(
        project_id=config.project_id,
        location=config.location,
        staging_bucket=config.staging_bucket,
    )

    if client is not None:
        engine_config: dict[str, Any] = {
            "display_name": config.display_name,
            "description": config.description,
            "staging_bucket": config.staging_bucket,
            "requirements": config.requirements,
            "extra_packages": config.extra_packages,
            "env_vars": config.env_vars,
        }
        if config.resource_name:
            print(f"Updating existing Agent Engine: {config.resource_name}")
            remote_app = client.agent_engines.update(
                name=config.resource_name,
                agent=adk_app,
                config=engine_config,
            )
        else:
            print("Creating new Agent Engine...")
            remote_app = client.agent_engines.create(
                agent=adk_app,
                config=engine_config,
            )
        return remote_app, client

    # 相容舊版 SDK：模組級 vertexai.agent_engines.update / create
    agent_engines_mod = vertexai.agent_engines
    if config.resource_name:
        print(f"Updating existing Agent Engine (legacy SDK): {config.resource_name}")
        remote_app = agent_engines_mod.update(
            resource_name=config.resource_name,
            agent_engine=adk_app,
            requirements=config.requirements,
            extra_packages=config.extra_packages,
            env_vars=config.env_vars,
            display_name=config.display_name,
            description=config.description,
        )
    else:
        print("Creating new Agent Engine (legacy SDK)...")
        remote_app = agent_engines_mod.create(
            agent_engine=adk_app,
            requirements=config.requirements,
            extra_packages=config.extra_packages,
            env_vars=config.env_vars,
            display_name=config.display_name,
            description=config.description,
        )
    return remote_app, None


def main(argv: Optional[Sequence[str]] = None) -> int:
    """命令列主程式進入點。"""
    parser = build_arg_parser()
    args = parser.parse_args(list(argv) if argv is not None else None)

    git_hash = resolve_git_hash()
    try:
        root_agent, display_name, description = _load_agent_and_metadata(
            dry_run=args.dry_run,
            git_hash=git_hash,
        )
        config = resolve_deployment_config(
            args=args,
            display_name=display_name,
            description=description,
            git_hash=git_hash,
        )
    except Exception as exc:  # noqa: BLE001
        print(f"Configuration error: {exc}", file=sys.stderr)
        return 1

    if config.dry_run:
        print("\n[DRY RUN] Vertex AI Agent Engine Deployment Plan:")
        print(json.dumps(config.to_plan_dict(), indent=2, ensure_ascii=False))
        return 0

    print("\nDeploying to Vertex AI Agent Engine...")
    print(
        f"Project: {config.project_id}, Location: {config.location}, "
        f"Staging Bucket: {config.staging_bucket}"
    )
    print(f"Display Name: {config.display_name}")
    print(f"Extra Packages: {config.extra_packages}")
    print(f"Requirements: {config.requirements}")
    print(f"Env Vars: {config.env_vars}")

    try:
        remote_app, client = deploy_agent_engine(config=config, root_agent=root_agent)
    except Exception as exc:  # noqa: BLE001
        print(f"\nDeployment failed: {exc}", file=sys.stderr)
        return 1

    deployed_resource = _get_engine_resource_name(remote_app)
    print()
    print(f"Resource Name: {deployed_resource}")
    if deployed_resource:
        query_url = (
            f"https://{config.location}-aiplatform.googleapis.com/v1/"
            f"{deployed_resource}:query"
        )
        stream_query_url = (
            f"https://{config.location}-aiplatform.googleapis.com/v1/"
            f"{deployed_resource}:streamQuery?alt=sse"
        )
        print(f"Query URL: {query_url}")
        print(f"Stream Query URL: {stream_query_url}")

    # 僅在建立新 Agent Engine 時清理舊版本；原地更新不會產生重複資源
    if not config.resource_name:
        cleanup_old_agents(
            display_name=config.display_name,
            keep_count=config.keep_count,
            client=client,
        )

    return 0


if __name__ == "__main__":
    sys.exit(main())
