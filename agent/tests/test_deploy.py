"""QKMJ AI Agent 部署腳本 (agent/deploy.py) 與設定檔的離線單元測試。

全程以 mock 隔離 Vertex AI SDK，不需安裝 GCP 相依套件或連線雲端即可執行。
"""

from __future__ import annotations

import asyncio
import contextlib
from datetime import datetime, timezone
import io
import json
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

import importlib.util

# 確保不論從何處執行測試皆可正確匯入 agent.deploy
TEST_DIR = os.path.dirname(os.path.abspath(__file__))
AGENT_DIR = os.path.dirname(TEST_DIR)
PROJECT_DIR = os.path.dirname(AGENT_DIR)
if PROJECT_DIR not in sys.path:
    sys.path.insert(0, PROJECT_DIR)

try:
    from agent import deploy  # noqa: E402
except ModuleNotFoundError as _import_exc:
    # 若本地離線環境尚未安裝 google-adk/pydantic，agent/__init__.py 匯入 root_agent 可能失敗；
    # 直接載入 agent/deploy.py 確保部署邏輯的離線單元測試不受第三方 SDK 影響。
    if (_import_exc.name or "").split(".", 1)[0] not in {
        "google",
        "vertexai",
        "pydantic",
    }:
        raise
    _deploy_path = os.path.join(AGENT_DIR, "deploy.py")
    _spec = importlib.util.spec_from_file_location(
        "agent_deploy_offline", _deploy_path
    )
    if _spec is None or _spec.loader is None:
        raise
    deploy = importlib.util.module_from_spec(_spec)
    sys.modules[_spec.name] = deploy
    _spec.loader.exec_module(deploy)


def _make_client_engine(
    resource_name: str,
    display_name: str,
    create_time: datetime | None,
) -> types.SimpleNamespace:
    """建立模擬新版 vertexai.Client 回傳的 AgentEngine 物件（含 api_resource）。"""
    return types.SimpleNamespace(
        api_resource=types.SimpleNamespace(
            name=resource_name,
            display_name=display_name,
            create_time=create_time,
        )
    )


def _make_legacy_engine(
    resource_name: str,
    display_name: str,
    create_time: datetime | None,
) -> types.SimpleNamespace:
    """建立模擬舊版 vertexai.agent_engines 回傳的 AgentEngine 物件。"""
    return types.SimpleNamespace(
        resource_name=resource_name,
        display_name=display_name,
        create_time=create_time,
    )


def _make_fake_root_agent(
    name: str = "QK_Agent",
    description: str = "QKMJ Mahjong Agent, My name is Agent Q [abc1234]",
) -> types.SimpleNamespace:
    """建立模擬 ADK root_agent 物件。"""
    return types.SimpleNamespace(name=name, description=description)


class RequirementsAndConfigTests(unittest.TestCase):
    """驗證 requirements.txt 與 eval_config.json 解析邏輯。"""

    def test_get_requirements_parses_repo_file_without_stale_pins(self) -> None:
        reqs = deploy.get_requirements()
        self.assertIn("google-adk>=1.25.0", reqs)
        self.assertIn("google-adk[eval]>=1.25.0", reqs)
        self.assertIn(
            "google-cloud-aiplatform[adk,agent_engines]>=1.133.0", reqs
        )
        self.assertIn("google-genai>=1.57.0", reqs)
        self.assertIn("pydantic>=2.10.0", reqs)

        for req in reqs:
            self.assertFalse(req.startswith("#"))
            self.assertTrue(req.strip())
            self.assertNotIn("pytest", req.lower())
            self.assertNotEqual(req, "pydantic==2.12.5")
            self.assertNotEqual(req, "cloudpickle==3.1.2")

    def test_get_requirements_excludes_comments_blanks_and_test_packages(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            req_path = os.path.join(tmpdir, "requirements.txt")
            with open(req_path, "w", encoding="utf-8") as handle:
                handle.write(
                    "\n"
                    "# Full line comment\n"
                    "google-adk>=1.25.0  # inline comment\n"
                    "google-adk>=1.25.0\n"
                    "pytest>=8.0.0\n"
                    "pytest-cov>=5.0.0\n"
                    "pydantic>=2.10.0\n"
                )
            reqs = deploy.get_requirements(req_path)
            self.assertEqual(reqs, ["google-adk>=1.25.0", "pydantic>=2.10.0"])

    def test_eval_config_json_has_no_tool_trajectory_and_valid_schema(self) -> None:
        eval_config_path = os.path.join(AGENT_DIR, "eval_config.json")
        with open(eval_config_path, "r", encoding="utf-8") as handle:
            data = json.load(handle)

        self.assertIn("criteria", data)
        self.assertEqual(data["criteria"], {"response_match_score": 0.9})
        self.assertNotIn("tool_trajectory_avg_score", data["criteria"])
        self.assertEqual(data["parallelism"], 4)


class CleanupOldAgentsTests(unittest.TestCase):
    """驗證舊版本 Agent Engine 清理精確比對 display_name 與排序刪除邏輯。"""

    def test_cleanup_client_api_exact_display_name_and_oldest_deleted(self) -> None:
        engines = [
            _make_client_engine(
                "projects/p/locations/asia-east1/reasoningEngines/1",
                "QK_Agent",
                datetime(2026, 1, 1, tzinfo=timezone.utc),
            ),
            _make_client_engine(
                "projects/p/locations/asia-east1/reasoningEngines/5",
                "QK_Agent",
                datetime(2026, 1, 5, tzinfo=timezone.utc),
            ),
            _make_client_engine(
                "projects/p/locations/asia-east1/reasoningEngines/3",
                "QK_Agent",
                datetime(2026, 1, 3, tzinfo=timezone.utc),
            ),
            _make_client_engine(
                "projects/p/locations/asia-east1/reasoningEngines/2",
                "QK_Agent",
                datetime(2026, 1, 2, tzinfo=timezone.utc),
            ),
            _make_client_engine(
                "projects/p/locations/asia-east1/reasoningEngines/4",
                "QK_Agent",
                datetime(2026, 1, 4, tzinfo=timezone.utc),
            ),
            # 含有空白的舊名稱與其他名稱絕不可被誤刪
            _make_client_engine(
                "projects/p/locations/asia-east1/reasoningEngines/90",
                "QK Agent",
                datetime(2025, 12, 1, tzinfo=timezone.utc),
            ),
            _make_client_engine(
                "projects/p/locations/asia-east1/reasoningEngines/91",
                "Other_Agent",
                datetime(2025, 12, 2, tzinfo=timezone.utc),
            ),
        ]

        mock_client = mock.MagicMock()
        mock_client.agent_engines.list.return_value = engines

        deleted = deploy.cleanup_old_agents(
            display_name="QK_Agent",
            keep_count=3,
            client=mock_client,
        )

        expected_deleted = [
            "projects/p/locations/asia-east1/reasoningEngines/2",
            "projects/p/locations/asia-east1/reasoningEngines/1",
        ]
        self.assertEqual(deleted, expected_deleted)
        mock_client.agent_engines.delete.assert_has_calls(
            [
                mock.call(name=expected_deleted[0], force=True),
                mock.call(name=expected_deleted[1], force=True),
            ]
        )
        self.assertEqual(mock_client.agent_engines.delete.call_count, 2)

    def test_cleanup_legacy_sdk_fallback(self) -> None:
        engines = [
            _make_legacy_engine(
                "projects/p/locations/us-central1/reasoningEngines/10",
                "QK_Agent",
                datetime(2026, 2, 1, tzinfo=timezone.utc),
            ),
            _make_legacy_engine(
                "projects/p/locations/us-central1/reasoningEngines/11",
                "QK_Agent",
                datetime(2026, 2, 2, tzinfo=timezone.utc),
            ),
            _make_legacy_engine(
                "projects/p/locations/us-central1/reasoningEngines/12",
                "QK_Agent",
                None,
            ),
        ]

        fake_vertexai = types.SimpleNamespace(
            agent_engines=mock.MagicMock()
        )
        fake_vertexai.agent_engines.list.return_value = engines

        with mock.patch.object(deploy, "vertexai", fake_vertexai):
            deleted = deploy.cleanup_old_agents(
                display_name="QK_Agent",
                keep_count=1,
                client=None,
            )

        expected_deleted = [
            "projects/p/locations/us-central1/reasoningEngines/10",
            "projects/p/locations/us-central1/reasoningEngines/12",
        ]
        self.assertEqual(deleted, expected_deleted)
        fake_vertexai.agent_engines.delete.assert_has_calls(
            [
                mock.call(resource_name=expected_deleted[0], force=True),
                mock.call(resource_name=expected_deleted[1], force=True),
            ]
        )

    def test_cleanup_rejects_negative_keep_count(self) -> None:
        with self.assertRaises(ValueError):
            deploy.cleanup_old_agents(display_name="QK_Agent", keep_count=-1)


class DeployDispatchTests(unittest.TestCase):
    """驗證 Create / Idempotent Update / Legacy Fallback / Dry-Run 部署流程。"""

    def _run_main_with_client_mock(
        self,
        argv: list[str],
        env: dict[str, str],
        existing_engines: list[Any] | None = None,
    ) -> tuple[int, mock.MagicMock, str, str]:
        fake_agent = _make_fake_root_agent()
        fake_adk_instance = mock.MagicMock(name="GlobalAdkAppInstance")
        mock_client = mock.MagicMock(name="VertexClient")
        mock_client.agent_engines.create.return_value = _make_client_engine(
            "projects/test-proj/locations/asia-east1/reasoningEngines/12345",
            "QK_Agent",
            datetime(2026, 3, 1, tzinfo=timezone.utc),
        )
        mock_client.agent_engines.update.return_value = _make_client_engine(
            "projects/test-proj/locations/asia-east1/reasoningEngines/99999",
            "QK_Agent",
            datetime(2026, 3, 1, tzinfo=timezone.utc),
        )
        mock_client.agent_engines.list.return_value = existing_engines or []

        fake_vertexai = mock.MagicMock(name="vertexai")
        fake_vertexai.Client.return_value = mock_client

        stdout_buf = io.StringIO()
        stderr_buf = io.StringIO()

        with (
            mock.patch.dict(os.environ, env, clear=True),
            mock.patch.object(deploy, "vertexai", fake_vertexai),
            mock.patch.object(
                deploy, "GlobalAdkApp", return_value=fake_adk_instance
            ) as mock_adk_cls,
            mock.patch.object(
                deploy,
                "_load_agent_and_metadata",
                return_value=(fake_agent, fake_agent.name, fake_agent.description),
            ),
            contextlib.redirect_stdout(stdout_buf),
            contextlib.redirect_stderr(stderr_buf),
        ):
            exit_code = deploy.main(argv)
            if exit_code == 0 and "--dry-run" not in argv:
                mock_adk_cls.assert_called_once_with(
                    agent=fake_agent, enable_tracing=True
                )

        return exit_code, mock_client, stdout_buf.getvalue(), stderr_buf.getvalue()

    def test_create_dispatch_bundles_agent_env_vars_and_cleans_up_exact_name(
        self,
    ) -> None:
        old_engines = [
            _make_client_engine(
                f"projects/test-proj/locations/asia-east1/reasoningEngines/{idx}",
                "QK_Agent",
                datetime(2026, 3, idx, tzinfo=timezone.utc),
            )
            for idx in range(1, 5)
        ]

        exit_code, mock_client, stdout, _ = self._run_main_with_client_mock(
            argv=[
                "--project",
                "test-proj",
                "--location",
                "asia-east1",
                "--staging-bucket",
                "gs://test-bucket",
                "--keep-count",
                "2",
            ],
            env={
                "GIT_HASH": "abc1234",
                "QK_AGENT_MODEL": "gemini-3-flash-preview",
                "QK_THINKING_LEVEL": "LOW",
            },
            existing_engines=old_engines,
        )

        self.assertEqual(exit_code, 0)
        mock_client.agent_engines.create.assert_called_once()
        mock_client.agent_engines.update.assert_not_called()

        create_kwargs = mock_client.agent_engines.create.call_args.kwargs
        config = create_kwargs["config"]
        self.assertEqual(config["display_name"], "QK_Agent")
        self.assertEqual(config["staging_bucket"], "gs://test-bucket")
        self.assertIn("agent", config["extra_packages"])
        self.assertEqual(
            config["env_vars"]["GOOGLE_GENAI_USE_VERTEXAI"], "TRUE"
        )
        self.assertEqual(config["env_vars"]["GEMINI_MODEL_LOCATION"], "global")
        self.assertEqual(config["env_vars"]["GIT_HASH"], "abc1234")
        self.assertEqual(
            config["env_vars"]["QK_AGENT_MODEL"], "gemini-3-flash-preview"
        )
        self.assertEqual(config["env_vars"]["QK_THINKING_LEVEL"], "LOW")

        # 驗證建立後自動清理了最舊的 2 個 QK_Agent（非錯誤的 "QK Agent"）
        self.assertEqual(mock_client.agent_engines.delete.call_count, 2)
        self.assertIn("QK_Agent", stdout)

    def test_idempotent_update_via_cli_resource_name(self) -> None:
        target_resource = (
            "projects/test-proj/locations/asia-east1/reasoningEngines/99999"
        )
        exit_code, mock_client, _, _ = self._run_main_with_client_mock(
            argv=[
                "--project",
                "test-proj",
                "--location",
                "asia-east1",
                "--staging-bucket",
                "gs://test-bucket",
                "--resource-name",
                target_resource,
            ],
            env={"GIT_HASH": "def5678"},
        )

        self.assertEqual(exit_code, 0)
        mock_client.agent_engines.update.assert_called_once()
        mock_client.agent_engines.create.assert_not_called()
        mock_client.agent_engines.list.assert_not_called()

        update_kwargs = mock_client.agent_engines.update.call_args.kwargs
        self.assertEqual(update_kwargs["name"], target_resource)
        self.assertIn("agent", update_kwargs["config"]["extra_packages"])
        self.assertEqual(
            update_kwargs["config"]["env_vars"]["GIT_HASH"], "def5678"
        )

    def test_idempotent_update_via_env_agent_engine_resource_name(self) -> None:
        target_resource = (
            "projects/test-proj/locations/asia-east1/reasoningEngines/88888"
        )
        exit_code, mock_client, _, _ = self._run_main_with_client_mock(
            argv=[],
            env={
                "GCP_PROJECT_ID": "test-proj",
                "GCP_REGION": "asia-east1",
                "GCS_STAGING_BUCKET": "gs://test-bucket",
                "AGENT_ENGINE_RESOURCE_NAME": target_resource,
                "GIT_HASH": "1122334",
            },
        )

        self.assertEqual(exit_code, 0)
        mock_client.agent_engines.update.assert_called_once()
        self.assertEqual(
            mock_client.agent_engines.update.call_args.kwargs["name"],
            target_resource,
        )

    def test_idempotent_update_via_short_ai_agentengine_resourceid(self) -> None:
        exit_code, mock_client, _, _ = self._run_main_with_client_mock(
            argv=[],
            env={
                "GOOGLE_CLOUD_PROJECT": "test-proj",
                "GOOGLE_CLOUD_LOCATION": "asia-east1",
                "GCS_STAGING_BUCKET": "gs://test-bucket",
                "AI_AGENTENGINE_RESOURCEID": "77777",
                "GIT_HASH": "5566778",
            },
        )

        self.assertEqual(exit_code, 0)
        mock_client.agent_engines.update.assert_called_once()
        self.assertEqual(
            mock_client.agent_engines.update.call_args.kwargs["name"],
            "projects/test-proj/locations/asia-east1/reasoningEngines/77777",
        )

    def test_legacy_sdk_fallback_create_and_update(self) -> None:
        fake_agent = _make_fake_root_agent()
        fake_adk_instance = mock.MagicMock()
        # 故意不提供 Client 屬性，驗證退回舊版 vertexai.init + vertexai.agent_engines
        legacy_agent_engines = mock.MagicMock()
        legacy_agent_engines.create.return_value = _make_legacy_engine(
            "projects/p/locations/us-central1/reasoningEngines/1",
            "QK_Agent",
            datetime(2026, 3, 1, tzinfo=timezone.utc),
        )
        legacy_agent_engines.update.return_value = _make_legacy_engine(
            "projects/p/locations/us-central1/reasoningEngines/2",
            "QK_Agent",
            datetime(2026, 3, 1, tzinfo=timezone.utc),
        )
        legacy_agent_engines.list.return_value = []
        legacy_vertexai = types.SimpleNamespace(
            init=mock.MagicMock(),
            agent_engines=legacy_agent_engines,
        )

        with (
            mock.patch.dict(os.environ, {"GIT_HASH": "legacy1"}, clear=True),
            mock.patch.object(deploy, "vertexai", legacy_vertexai),
            mock.patch.object(
                deploy, "GlobalAdkApp", return_value=fake_adk_instance
            ),
            mock.patch.object(
                deploy,
                "_load_agent_and_metadata",
                return_value=(fake_agent, fake_agent.name, fake_agent.description),
            ),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            rc_create = deploy.main(
                [
                    "--project",
                    "p",
                    "--staging-bucket",
                    "gs://b",
                ]
            )
            rc_update = deploy.main(
                [
                    "--project",
                    "p",
                    "--staging-bucket",
                    "gs://b",
                    "--resource-name",
                    "2",
                ]
            )

        self.assertEqual(rc_create, 0)
        self.assertEqual(rc_update, 0)
        self.assertEqual(legacy_vertexai.init.call_count, 2)
        create_kwargs = legacy_agent_engines.create.call_args.kwargs
        self.assertIn("agent", create_kwargs["extra_packages"])
        self.assertEqual(create_kwargs["env_vars"]["GIT_HASH"], "legacy1")
        update_kwargs = legacy_agent_engines.update.call_args.kwargs
        self.assertEqual(
            update_kwargs["resource_name"],
            "projects/p/locations/us-central1/reasoningEngines/2",
        )

    def test_dry_run_succeeds_with_placeholders_and_no_gcp_calls(self) -> None:
        fake_vertexai = mock.MagicMock(name="vertexai")
        stdout_buf = io.StringIO()

        with (
            mock.patch.dict(os.environ, {"GIT_HASH": "dryrun1"}, clear=True),
            mock.patch.object(deploy, "vertexai", fake_vertexai),
            contextlib.redirect_stdout(stdout_buf),
        ):
            rc = deploy.main(["--dry-run"])

        self.assertEqual(rc, 0)
        fake_vertexai.Client.assert_not_called()
        fake_vertexai.init.assert_not_called()
        fake_vertexai.agent_engines.create.assert_not_called()
        output = stdout_buf.getvalue()
        self.assertIn("[DRY RUN]", output)
        self.assertIn('"display_name": "QK_Agent"', output)
        self.assertIn('"agent"', output)
        self.assertIn('"GIT_HASH": "dryrun1"', output)

    def test_dry_run_with_explicit_args_succeeds_without_gcp_calls(self) -> None:
        fake_vertexai = mock.MagicMock(name="vertexai")
        stdout_buf = io.StringIO()

        with (
            mock.patch.dict(os.environ, {"GIT_HASH": "dryrun2"}, clear=True),
            mock.patch.object(deploy, "vertexai", fake_vertexai),
            contextlib.redirect_stdout(stdout_buf),
        ):
            rc = deploy.main(
                [
                    "--dry-run",
                    "--project",
                    "test-proj",
                    "--staging-bucket",
                    "gs://test-bucket",
                ]
            )

        self.assertEqual(rc, 0)
        fake_vertexai.Client.assert_not_called()
        fake_vertexai.init.assert_not_called()
        output = stdout_buf.getvalue()
        self.assertIn('"project_id": "test-proj"', output)
        self.assertIn('"staging_bucket": "gs://test-bucket"', output)

    def test_missing_required_config_returns_error_without_dry_run(self) -> None:
        stderr_buf = io.StringIO()
        with (
            mock.patch.dict(os.environ, {}, clear=True),
            mock.patch.object(
                deploy,
                "_load_agent_and_metadata",
                return_value=(_make_fake_root_agent(), "QK_Agent", "desc"),
            ),
            contextlib.redirect_stderr(stderr_buf),
        ):
            rc_missing = deploy.main([])
            rc_bad_bucket = deploy.main(
                ["--project", "my-proj", "--staging-bucket", "not-a-gcs-uri"]
            )

        self.assertEqual(rc_missing, 1)
        self.assertEqual(rc_bad_bucket, 1)
        err_text = stderr_buf.getvalue()
        self.assertIn("--project", err_text)
        self.assertIn("--staging-bucket", err_text)
        self.assertIn("gs://", err_text)


class GlobalAdkAppTests(unittest.TestCase):
    """驗證 GlobalAdkApp 在 set_up / query / stream_query 強制設定 global 路由。"""

    def test_global_routing_mixin_methods_and_operations(self) -> None:
        events_observed: list[tuple[str, str | None, str | None]] = []

        class FakeBaseAdkApp:
            def set_up(self) -> None:
                events_observed.append(
                    (
                        "base_set_up",
                        os.environ.get("GOOGLE_CLOUD_LOCATION"),
                        os.environ.get("GOOGLE_GENAI_USE_VERTEXAI"),
                    )
                )

            def query(self, **kwargs: Any) -> dict[str, Any]:
                events_observed.append(
                    (
                        "base_query",
                        os.environ.get("GOOGLE_CLOUD_LOCATION"),
                        os.environ.get("GOOGLE_GENAI_USE_VERTEXAI"),
                    )
                )
                return {"echo": kwargs}

            def stream_query(self, **kwargs: Any):
                events_observed.append(
                    (
                        "base_stream_query",
                        os.environ.get("GOOGLE_CLOUD_LOCATION"),
                        os.environ.get("GOOGLE_GENAI_USE_VERTEXAI"),
                    )
                )
                yield {"chunk": 1, "msg": kwargs.get("message")}
                yield {"chunk": 2, "msg": kwargs.get("message")}

            async def async_stream_query(self, **kwargs: Any):
                events_observed.append(
                    (
                        "base_async_stream_query",
                        os.environ.get("GOOGLE_CLOUD_LOCATION"),
                        os.environ.get("GOOGLE_GENAI_USE_VERTEXAI"),
                    )
                )
                yield {"async_chunk": kwargs.get("message")}

            def register_operations(self) -> dict[str, list[str]]:
                return {
                    "": ["create_session"],
                    "async": ["async_create_session"],
                    "stream": ["stream_query"],
                    "async_stream": ["async_stream_query"],
                }

        class TestableGlobalAdkApp(deploy._GlobalRoutingMixin, FakeBaseAdkApp):
            pass

        self.assertTrue(
            issubclass(deploy.GlobalAdkApp, deploy._GlobalRoutingMixin)
        )

        fake_vertexai = types.SimpleNamespace(init=mock.MagicMock())
        app = TestableGlobalAdkApp()

        with (
            mock.patch.dict(
                os.environ,
                {"GOOGLE_CLOUD_LOCATION": "asia-east1"},
                clear=True,
            ),
            mock.patch.object(deploy, "vertexai", fake_vertexai),
        ):
            app.set_up()
            fake_vertexai.init.assert_called_once()
            self.assertEqual(os.environ["GOOGLE_CLOUD_LOCATION"], "global")
            self.assertEqual(os.environ["GOOGLE_GENAI_USE_VERTEXAI"], "TRUE")

            # 即使外部環境遭覆寫，query / stream_query / async_stream_query 皆會重新鎖定為 global
            os.environ["GOOGLE_CLOUD_LOCATION"] = "us-central1"
            os.environ["GOOGLE_GENAI_USE_VERTEXAI"] = "FALSE"
            resp = app.query(message="discard")
            self.assertEqual(resp, {"echo": {"message": "discard"}})
            self.assertEqual(events_observed[-1], ("base_query", "global", "TRUE"))

            os.environ["GOOGLE_CLOUD_LOCATION"] = "us-central1"
            streamed = list(app.stream_query(message="claim"))
            self.assertEqual(
                streamed,
                [
                    {"chunk": 1, "msg": "claim"},
                    {"chunk": 2, "msg": "claim"},
                ],
            )
            self.assertEqual(
                events_observed[-1], ("base_stream_query", "global", "TRUE")
            )

            os.environ["GOOGLE_CLOUD_LOCATION"] = "us-central1"

            async def _collect() -> list[dict[str, Any]]:
                return [
                    item async for item in app.async_stream_query(message="hu")
                ]

            async_items = asyncio.run(_collect())
            self.assertEqual(async_items, [{"async_chunk": "hu"}])
            self.assertEqual(
                events_observed[-1],
                ("base_async_stream_query", "global", "TRUE"),
            )

        ops = app.register_operations()
        self.assertIn("query", ops[""])
        self.assertIn("async_create_session", ops["async"])
        self.assertIn("stream_query", ops["stream"])

    def test_query_falls_back_to_stream_query_when_parent_lacks_query(
        self,
    ) -> None:
        class StreamOnlyBaseAdkApp:
            def stream_query(self, **kwargs: Any):
                yield {"content": {"parts": [{"text": '{"action":"pass"}'}]}}

        class StreamOnlyGlobalApp(
            deploy._GlobalRoutingMixin, StreamOnlyBaseAdkApp
        ):
            pass

        with mock.patch.dict(os.environ, {}, clear=True):
            result = StreamOnlyGlobalApp().query(message="claim")
            self.assertEqual(os.environ["GOOGLE_CLOUD_LOCATION"], "global")
            self.assertEqual(os.environ["GOOGLE_GENAI_USE_VERTEXAI"], "TRUE")

        self.assertEqual(
            result, {"content": {"parts": [{"text": '{"action":"pass"}'}]}}
        )


if __name__ == "__main__":
    unittest.main()
