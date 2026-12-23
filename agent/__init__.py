"""QKMJ AI Agent 套件公開匯出介面。

匯出 `root_agent`、`app`、`build_root_agent`、`AgentConfig` 與
`resolve_git_hash`，同時支援 `adk web`、`adk eval`、`agent/deploy.py`
以及無 ADK 相依的離線單元測試環境。
"""

from __future__ import annotations

from typing import Any

from .config import AgentConfig, load_agent_config, resolve_git_hash

__all__ = [
    "AgentConfig",
    "app",
    "build_app",
    "build_root_agent",
    "load_agent_config",
    "resolve_git_hash",
    "root_agent",
]

_ADK_EXPORTS = frozenset({"app", "build_app", "build_root_agent", "root_agent"})

try:
  from .agent import app, build_app, build_root_agent, root_agent
except ModuleNotFoundError as _exc:
  # 僅在本地測試環境未安裝 google-adk / google-genai 時延遲載入，
  # 讓 agent.config、agent.schemas、agent.callbacks 與 agent.deploy --dry-run 可獨立運作。
  if not (
      _exc.name and (_exc.name == "google" or _exc.name.startswith("google."))
  ):
    raise


def __getattr__(name: str) -> Any:
  """延遲匯出相依 Google ADK 的物件，兼顧標準存取與離線測試。"""
  if name in _ADK_EXPORTS:
    from . import agent as _agent_module  # pylint: disable=import-outside-toplevel

    return getattr(_agent_module, name)
  raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


def __dir__() -> list[str]:
  """回傳包含公開匯出符號的完整屬性列表。"""
  return sorted(set(globals().keys()) | set(__all__))
