"""QKMJ AI Agent 核心建構模組 (Google ADK)。

組裝現代化 `LlmAgent`（含 `BuiltInPlanner`、Pydantic v2 `output_schema`、
低溫 `GenerateContentConfig` 與前後防護回呼）以及 ADK `App` 執行容器
（搭配滑動視窗 `EventsCompactionConfig` 控制多回合長局脈絡成本）。
"""

from __future__ import annotations

import logging
from typing import Any, Optional

from google.adk.agents import LlmAgent
from google.adk.planners import BuiltInPlanner
from google.genai import types

try:
  from google.adk.apps import App
except ImportError:
  try:
    from google.adk.apps.app import App
  except ImportError:
    App = None  # type: ignore[assignment,misc]

try:
  from google.adk.apps import EventsCompactionConfig
except ImportError:
  try:
    from google.adk.apps.app import EventsCompactionConfig
  except ImportError:
    EventsCompactionConfig = None  # type: ignore[assignment,misc]

from .callbacks import (
    capture_game_state_callback,
    validate_and_repair_decision_callback,
)
from .config import AgentConfig, load_agent_config, resolve_thinking_level
from .prompts import MAHJONG_INSTRUCTION
from .schemas import MahjongDecision

logger = logging.getLogger(__name__)


def build_root_agent(config: Optional[AgentConfig] = None) -> LlmAgent:
  """依據 `AgentConfig` 建立 QKMJ 麻將 `LlmAgent` 實例。"""
  cfg = config or load_agent_config()

  thinking_level = resolve_thinking_level(cfg.thinking_level, types)
  thinking_config = types.ThinkingConfig(
      thinking_level=thinking_level,
      include_thoughts=cfg.include_thoughts,
  )
  generate_content_config = types.GenerateContentConfig(
      temperature=cfg.temperature,
      max_output_tokens=cfg.max_output_tokens,
  )

  return LlmAgent(
      model=cfg.model,
      name=cfg.agent_name,
      description=cfg.description,
      instruction=MAHJONG_INSTRUCTION,
      planner=BuiltInPlanner(thinking_config=thinking_config),
      output_schema=MahjongDecision,
      generate_content_config=generate_content_config,
      before_model_callback=capture_game_state_callback,
      after_model_callback=validate_and_repair_decision_callback,
  )


def build_app(
    agent: Optional[LlmAgent] = None,
    config: Optional[AgentConfig] = None,
) -> Any:
  """將 `root_agent` 包裝為支援事件壓縮的 ADK `App` 容器。"""
  if App is None:
    return None

  cfg = config or load_agent_config()
  target_agent = agent or build_root_agent(cfg)

  compaction_config = None
  if EventsCompactionConfig is not None:
    try:
      compaction_config = EventsCompactionConfig(
          compaction_interval=cfg.compaction_interval,
          overlap_size=cfg.compaction_overlap,
      )
    except TypeError as exc:
      logger.warning(
          "EventsCompactionConfig signature mismatch; disabling compaction: %s",
          exc,
      )

  if compaction_config is not None:
    try:
      return App(
          name=cfg.app_name,
          root_agent=target_agent,
          events_compaction_config=compaction_config,
      )
    except TypeError as exc:
      logger.warning(
          "App does not accept events_compaction_config; falling back: %s",
          exc,
      )

  return App(name=cfg.app_name, root_agent=target_agent)


_DEFAULT_CONFIG = load_agent_config()
root_agent = build_root_agent(_DEFAULT_CONFIG)
app = build_app(root_agent, _DEFAULT_CONFIG)
