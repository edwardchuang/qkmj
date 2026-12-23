"""QKMJ AI Agent 設定與版本雜湊解析模組。

提供以環境變數驅動的不可變設定資料類別 (`AgentConfig`)、
多層級優先順序的 Git commit hash 解析 (`resolve_git_hash`)，
以及 Gemini `ThinkingLevel` 列舉轉換輔助函式。
"""

from __future__ import annotations

from dataclasses import dataclass
import importlib
import os
import subprocess
from typing import Any

DEFAULT_MODEL = "gemini-3-flash-preview"
DEFAULT_AGENT_NAME = "QK_Agent"
DEFAULT_APP_NAME = "agent"
DEFAULT_THINKING_LEVEL = "MINIMAL"
DEFAULT_INCLUDE_THOUGHTS = True
DEFAULT_TEMPERATURE = 0.1
DEFAULT_MAX_OUTPUT_TOKENS = 1024
DEFAULT_COMPACTION_INTERVAL = 6
DEFAULT_COMPACTION_OVERLAP = 2

_GIT_COMMAND_TIMEOUT_SECONDS = 2
_TRUE_VALUES = frozenset({"1", "true", "yes", "on"})
_FALSE_VALUES = frozenset({"0", "false", "no", "off"})


def _parse_bool_env(name: str, default: bool) -> bool:
  """解析布林型別環境變數，無效值時安全退回預設值。"""
  raw = os.getenv(name)
  if raw is None:
    return default
  normalized = raw.strip().lower()
  if normalized in _TRUE_VALUES:
    return True
  if normalized in _FALSE_VALUES:
    return False
  return default


def _parse_float_env(name: str, default: float) -> float:
  """解析浮點數型別環境變數，無效值時安全退回預設值。"""
  raw = os.getenv(name)
  if raw is None or not raw.strip():
    return default
  try:
    value = float(raw.strip())
  except ValueError:
    return default
  if value < 0.0:
    return default
  return value


def _parse_int_env(
    name: str,
    default: int,
    *,
    min_value: int = 0,
) -> int:
  """解析整數型別環境變數並檢查下限，無效值時安全退回預設值。"""
  raw = os.getenv(name)
  if raw is None or not raw.strip():
    return default
  try:
    value = int(raw.strip())
  except ValueError:
    return default
  if value < min_value:
    return default
  return value


def resolve_git_hash() -> str:
  """依優先順序解析目前 Agent 的 Git 短雜湊值。

  優先順序：
  1. 環境變數 ``GIT_HASH``
  2. 選用模組 ``agent.version.GIT_HASH``
  3. 執行 ``git rev-parse --short HEAD``（逾時 2 秒）
  4. 退回 ``"unknown"``
  """
  env_hash = os.getenv("GIT_HASH", "").strip()
  if env_hash:
    return env_hash

  try:
    version_mod = importlib.import_module("agent.version")
    module_hash = getattr(version_mod, "GIT_HASH", "")
    if isinstance(module_hash, str) and module_hash.strip():
      return module_hash.strip()
  except (ImportError, AttributeError):
    pass

  try:
    repo_dir = os.path.dirname(os.path.abspath(__file__))
    result = subprocess.run(
        ["git", "rev-parse", "--short", "HEAD"],
        capture_output=True,
        text=True,
        timeout=_GIT_COMMAND_TIMEOUT_SECONDS,
        check=False,
        cwd=repo_dir,
    )
    if result.returncode == 0 and result.stdout.strip():
      return result.stdout.strip()
  except (OSError, subprocess.SubprocessError):
    pass

  return "unknown"


def resolve_thinking_level(level: str, types_module: Any = None) -> Any:
  """將思考層級字串轉換為 `google.genai.types.ThinkingLevel` 列舉（若可用）。

  若執行環境的 `types` 模組未提供 `ThinkingLevel` 或未定義對應成員，
  則回傳正規化後的字串以維持向下相容。
  """
  normalized = (level or DEFAULT_THINKING_LEVEL).strip().upper()
  if not normalized:
    normalized = DEFAULT_THINKING_LEVEL

  if types_module is None:
    try:
      from google.genai import types as genai_types  # pylint: disable=import-outside-toplevel

      types_module = genai_types
    except ImportError:
      return normalized

  thinking_enum = getattr(types_module, "ThinkingLevel", None)
  if thinking_enum is not None:
    enum_member = getattr(thinking_enum, normalized, None)
    if enum_member is not None:
      return enum_member
    try:
      return thinking_enum[normalized]
    except (KeyError, TypeError):
      pass

  return normalized


@dataclass(frozen=True)
class AgentConfig:
  """QKMJ AI Agent 的不可變執行期設定。"""

  model: str = DEFAULT_MODEL
  agent_name: str = DEFAULT_AGENT_NAME
  app_name: str = DEFAULT_APP_NAME
  thinking_level: str = DEFAULT_THINKING_LEVEL
  include_thoughts: bool = DEFAULT_INCLUDE_THOUGHTS
  temperature: float = DEFAULT_TEMPERATURE
  max_output_tokens: int = DEFAULT_MAX_OUTPUT_TOKENS
  compaction_interval: int = DEFAULT_COMPACTION_INTERVAL
  compaction_overlap: int = DEFAULT_COMPACTION_OVERLAP
  git_hash: str = "unknown"

  @property
  def description(self) -> str:
    """回傳包含 Git 版本雜湊的 Agent 描述字串。"""
    return f"QKMJ Mahjong Agent, My name is Agent Q [{self.git_hash}]"


def load_agent_config() -> AgentConfig:
  """從環境變數載入並建立 `AgentConfig` 實例。"""
  model = os.getenv("QK_AGENT_MODEL", DEFAULT_MODEL).strip() or DEFAULT_MODEL
  thinking_level = (
      os.getenv("QK_THINKING_LEVEL", DEFAULT_THINKING_LEVEL).strip().upper()
      or DEFAULT_THINKING_LEVEL
  )
  include_thoughts = _parse_bool_env(
      "QK_INCLUDE_THOUGHTS", DEFAULT_INCLUDE_THOUGHTS
  )
  temperature = _parse_float_env("QK_AGENT_TEMPERATURE", DEFAULT_TEMPERATURE)
  max_output_tokens = _parse_int_env(
      "QK_MAX_OUTPUT_TOKENS", DEFAULT_MAX_OUTPUT_TOKENS, min_value=1
  )
  compaction_interval = _parse_int_env(
      "QK_COMPACTION_INTERVAL", DEFAULT_COMPACTION_INTERVAL, min_value=1
  )
  compaction_overlap = _parse_int_env(
      "QK_COMPACTION_OVERLAP", DEFAULT_COMPACTION_OVERLAP, min_value=0
  )
  # 確保重疊視窗小於壓縮間隔，避免無效的滑動視窗設定
  if compaction_overlap >= compaction_interval:
    compaction_overlap = max(0, compaction_interval - 1)

  return AgentConfig(
      model=model,
      agent_name=DEFAULT_AGENT_NAME,
      app_name=DEFAULT_APP_NAME,
      thinking_level=thinking_level,
      include_thoughts=include_thoughts,
      temperature=temperature,
      max_output_tokens=max_output_tokens,
      compaction_interval=compaction_interval,
      compaction_overlap=compaction_overlap,
      git_hash=resolve_git_hash(),
  )
