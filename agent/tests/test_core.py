"""QKMJ AI Agent 核心離線單元測試。

涵蓋：
- `agent.config`: Git hash 解析優先順序、環境變數覆寫、`ThinkingLevel` 轉換
- `agent.schemas`: Pydantic v2 領域模型驗證、精簡 JSON 輸出與牌張/吃牌工具
- `agent.prompts`: 系統提示詞關鍵規約與內嵌範例合法性
- `agent.callbacks`: `discard`/`claim` 全分支合法性驗證、啟發式修復、
  Markdown 圍欄剝離、多片段思考內容保留，以及 ADK 回呼參數簽名檢查
- `agent.agent` & `agent.__init__`: 現代 ADK `LlmAgent` 與 `App` 建構接線
- `agent/sample/*.evalset.json`: 全部 6 份評測集結構與合法性回歸驗證
"""

from __future__ import annotations

from dataclasses import FrozenInstanceError
from enum import Enum
import importlib
import inspect
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from types import ModuleType, SimpleNamespace
import unittest
from unittest import mock

# 確保不論從專案根目錄或 agent/tests 目錄執行都能匯入 agent 套件
_REPO_ROOT = Path(__file__).resolve().parents[2]
if str(_REPO_ROOT) not in sys.path:
  sys.path.insert(0, str(_REPO_ROOT))

from agent.callbacks import (  # noqa: E402
    STATE_KEY_GAME_STATE,
    capture_game_state_callback,
    choose_heuristic_discard,
    is_legal_decision,
    parse_decision_text,
    strip_markdown_fences,
    validate_and_repair_decision_callback,
    validate_or_repair_decision,
)
from agent.config import (  # noqa: E402
    AgentConfig,
    load_agent_config,
    resolve_git_hash,
    resolve_thinking_level,
)
from agent.prompts import MAHJONG_INSTRUCTION  # noqa: E402
from agent.schemas import (  # noqa: E402
    GameState,
    MahjongDecision,
    ValidationError,
    is_honor_tile,
    is_suit_tile,
    is_terminal_tile,
    is_valid_eat_meld,
    is_valid_tile,
)


def _make_state(
    *,
    phase: str = "discard",
    new_card: int = 41,
    hand: list[int] | None = None,
    round_wind: int = 1,
    dealer: int = 1,
    my_seat: int = 1,
    turn_seat: int = 1,
    from_seat: int | None = None,
    remain_cards: int = 72,
    can_discard: bool = False,
    can_eat: bool = False,
    can_pong: bool = False,
    can_kang: bool = False,
    can_win: bool = False,
) -> GameState:
  """建立標準測試用 `GameState` 物件。"""
  event_payload: dict[str, object] = {"new_card": new_card}
  if from_seat is not None:
    event_payload["from_seat"] = from_seat

  player_payload: dict[str, object] = {
      "seat": my_seat,
      "score": 40000,
      "is_me": True,
      "melds": [],
      "discards": [],
      "flowers": [],
  }
  if hand is not None:
    player_payload["hand"] = list(hand)

  return GameState.model_validate({
      "cmd": "decision",
      "user_id": "test_player",
      "session_id": "test-session-001",
      "context": {
          "round_wind": round_wind,
          "dealer": dealer,
          "my_seat": my_seat,
          "turn_seat": turn_seat,
          "remain_cards": remain_cards,
          "phase": phase,
      },
      "event": event_payload,
      "players": [
          player_payload,
          {
              "seat": 2 if my_seat != 2 else 3,
              "score": 40000,
              "is_me": False,
              "hand_count": 16,
              "melds": [],
              "discards": [31, 9],
              "flowers": [],
          },
      ],
      "legal_actions": {
          "can_discard": can_discard,
          "can_eat": can_eat,
          "can_pong": can_pong,
          "can_kang": can_kang,
          "can_win": can_win,
      },
  })


class TestConfigAndVersion(unittest.TestCase):
  """測試 `agent/config.py` 的版本解析與設定載入。"""

  def test_resolve_git_hash_prefers_env_var(self) -> None:
    fake_version = ModuleType("agent.version")
    fake_version.GIT_HASH = "from_module"  # type: ignore[attr-defined]
    with (
        mock.patch.dict(os.environ, {"GIT_HASH": "abc1234"}, clear=False),
        mock.patch.dict(sys.modules, {"agent.version": fake_version}),
        mock.patch("agent.config.subprocess.run") as mock_run,
    ):
      self.assertEqual(resolve_git_hash(), "abc1234")
      mock_run.assert_not_called()

  def test_resolve_git_hash_falls_back_to_version_module(self) -> None:
    fake_version = ModuleType("agent.version")
    fake_version.GIT_HASH = "mod5678"  # type: ignore[attr-defined]
    with (
        mock.patch.dict(os.environ, {"GIT_HASH": "   "}, clear=False),
        mock.patch.dict(sys.modules, {"agent.version": fake_version}),
        mock.patch("agent.config.subprocess.run") as mock_run,
    ):
      self.assertEqual(resolve_git_hash(), "mod5678")
      mock_run.assert_not_called()

  def test_resolve_git_hash_falls_back_to_git_subprocess(self) -> None:
    completed = subprocess.CompletedProcess(
        args=["git", "rev-parse", "--short", "HEAD"],
        returncode=0,
        stdout="deadbee\n",
        stderr="",
    )
    with (
        mock.patch.dict(os.environ, {"GIT_HASH": ""}, clear=False),
        mock.patch.dict(sys.modules, {"agent.version": None}),
        mock.patch(
            "agent.config.subprocess.run", return_value=completed
        ) as mock_run,
    ):
      self.assertEqual(resolve_git_hash(), "deadbee")
      _, kwargs = mock_run.call_args
      self.assertEqual(kwargs.get("timeout"), 2)

  def test_resolve_git_hash_returns_unknown_on_timeout_or_error(self) -> None:
    with (
        mock.patch.dict(os.environ, {"GIT_HASH": ""}, clear=False),
        mock.patch.dict(sys.modules, {"agent.version": None}),
        mock.patch(
            "agent.config.subprocess.run",
            side_effect=subprocess.TimeoutExpired(cmd="git", timeout=2),
        ),
    ):
      self.assertEqual(resolve_git_hash(), "unknown")

  def test_load_agent_config_defaults_and_immutability(self) -> None:
    clean_env = {
        k: v
        for k, v in os.environ.items()
        if not k.startswith("QK_") and k != "GIT_HASH"
    }
    with (
        mock.patch.dict(os.environ, clean_env, clear=True),
        mock.patch("agent.config.resolve_git_hash", return_value="1a2b3c4"),
    ):
      cfg = load_agent_config()

    self.assertEqual(cfg.model, "gemini-3-flash-preview")
    self.assertEqual(cfg.agent_name, "QK_Agent")
    self.assertEqual(cfg.app_name, "agent")
    self.assertEqual(cfg.thinking_level, "MINIMAL")
    self.assertTrue(cfg.include_thoughts)
    self.assertAlmostEqual(cfg.temperature, 0.1)
    self.assertEqual(cfg.max_output_tokens, 1024)
    self.assertEqual(cfg.compaction_interval, 6)
    self.assertEqual(cfg.compaction_overlap, 2)
    self.assertEqual(cfg.git_hash, "1a2b3c4")
    self.assertEqual(
        cfg.description, "QKMJ Mahjong Agent, My name is Agent Q [1a2b3c4]"
    )

    with self.assertRaises(FrozenInstanceError):
      cfg.model = "other"  # type: ignore[misc]

  def test_load_agent_config_env_overrides_and_validation(self) -> None:
    env_overrides = {
        "QK_AGENT_MODEL": "gemini-3-pro-preview",
        "QK_THINKING_LEVEL": "low",
        "QK_INCLUDE_THOUGHTS": "false",
        "QK_AGENT_TEMPERATURE": "0.25",
        "QK_MAX_OUTPUT_TOKENS": "2048",
        "QK_COMPACTION_INTERVAL": "8",
        "QK_COMPACTION_OVERLAP": "3",
        "GIT_HASH": "cafebabe",
    }
    with mock.patch.dict(os.environ, env_overrides, clear=False):
      cfg = load_agent_config()

    self.assertEqual(cfg.model, "gemini-3-pro-preview")
    self.assertEqual(cfg.thinking_level, "LOW")
    self.assertFalse(cfg.include_thoughts)
    self.assertAlmostEqual(cfg.temperature, 0.25)
    self.assertEqual(cfg.max_output_tokens, 2048)
    self.assertEqual(cfg.compaction_interval, 8)
    self.assertEqual(cfg.compaction_overlap, 3)
    self.assertEqual(cfg.git_hash, "cafebabe")

  def test_load_agent_config_clamps_overlap_and_handles_invalid_env(self) -> None:
    env_overrides = {
        "QK_INCLUDE_THOUGHTS": "not-a-bool",
        "QK_AGENT_TEMPERATURE": "bad-float",
        "QK_MAX_OUTPUT_TOKENS": "-10",
        "QK_COMPACTION_INTERVAL": "4",
        "QK_COMPACTION_OVERLAP": "9",
    }
    with mock.patch.dict(os.environ, env_overrides, clear=False):
      cfg = load_agent_config()

    self.assertTrue(cfg.include_thoughts)
    self.assertAlmostEqual(cfg.temperature, 0.1)
    self.assertEqual(cfg.max_output_tokens, 1024)
    self.assertEqual(cfg.compaction_interval, 4)
    self.assertEqual(cfg.compaction_overlap, 3)

  def test_resolve_thinking_level_enum_and_string_fallback(self) -> None:
    class FakeThinkingLevel(Enum):
      MINIMAL = "MINIMAL"
      HIGH = "HIGH"

    fake_types = SimpleNamespace(ThinkingLevel=FakeThinkingLevel)
    self.assertIs(
        resolve_thinking_level("minimal", fake_types), FakeThinkingLevel.MINIMAL
    )
    self.assertIs(
        resolve_thinking_level("HIGH", fake_types), FakeThinkingLevel.HIGH
    )
    self.assertEqual(
        resolve_thinking_level("MEDIUM", SimpleNamespace()), "MEDIUM"
    )


class TestSchemasAndTileUtils(unittest.TestCase):
  """測試 `agent/schemas.py` 模型驗證與麻將牌張工具函式。"""

  def test_tile_classifiers(self) -> None:
    for tile in (1, 5, 9, 11, 15, 19, 21, 25, 29):
      self.assertTrue(is_valid_tile(tile))
      self.assertTrue(is_suit_tile(tile))
      self.assertFalse(is_honor_tile(tile))

    for tile in (31, 32, 33, 34, 41, 42, 43):
      self.assertTrue(is_valid_tile(tile))
      self.assertFalse(is_suit_tile(tile))
      self.assertTrue(is_honor_tile(tile))
      self.assertFalse(is_terminal_tile(tile))

    for tile in (1, 9, 11, 19, 21, 29):
      self.assertTrue(is_terminal_tile(tile))
    for tile in (2, 5, 8, 12, 18, 22, 28):
      self.assertFalse(is_terminal_tile(tile))

    for invalid in (0, 10, 20, 30, 35, 40, 44, 51, -1, True, False, "1"):
      self.assertFalse(is_valid_tile(invalid))

  def test_is_valid_eat_meld(self) -> None:
    hand = [1, 2, 4, 5, 8, 9, 11, 12, 23, 25, 31]
    # 三種順子位置（上吃、嵌張、下吃）與無序 meld_cards
    self.assertTrue(is_valid_eat_meld(3, [1, 2], hand))
    self.assertTrue(is_valid_eat_meld(3, [2, 1], hand))
    self.assertTrue(is_valid_eat_meld(3, [2, 4], hand))
    self.assertTrue(is_valid_eat_meld(3, [4, 5], hand))
    self.assertTrue(is_valid_eat_meld(24, [23, 25], hand))

    # 非法組合：跨花色、字牌、不連續、重複牌、手牌不足、長度錯誤
    self.assertFalse(is_valid_eat_meld(10, [8, 9], hand))
    self.assertFalse(is_valid_eat_meld(11, [9, 12], hand))
    self.assertFalse(is_valid_eat_meld(32, [31, 33], [31, 33]))
    self.assertFalse(is_valid_eat_meld(3, [1, 5], hand))
    self.assertFalse(is_valid_eat_meld(3, [2, 2], [2, 2]))
    self.assertFalse(is_valid_eat_meld(3, [1, 2], [1, 4, 5]))
    self.assertFalse(is_valid_eat_meld(3, [1], hand))
    self.assertFalse(is_valid_eat_meld(3, None, hand))

  def test_mahjong_decision_validation_and_compact_json(self) -> None:
    win = MahjongDecision(action="win")
    self.assertEqual(win.to_compact_json(), '{"action":"win"}')
    self.assertNotIn("null", win.to_compact_json())

    discard = MahjongDecision(action="discard", card=34)
    self.assertEqual(discard.to_compact_json(), '{"action":"discard","card":34}')

    eat = MahjongDecision(action="eat", card=23, meld_cards=[21, 22])
    self.assertEqual(
        eat.to_compact_json(),
        '{"action":"eat","card":23,"meld_cards":[21,22]}',
    )

    with self.assertRaises(ValidationError):
      MahjongDecision.model_validate({"action": "riichi"})

  def test_game_state_ignores_extra_fields_and_enforces_one_indexed_bounds(
      self,
  ) -> None:
    state = _make_state(phase="discard", new_card=15, hand=[1, 2, 3, 34])
    self.assertEqual(state.context.round_wind, 1)
    self.assertEqual(state.get_my_hand(), [1, 2, 3, 34])
    self.assertEqual(state.get_discardable_tiles(), [1, 2, 3, 34, 15])

    bad_payload = state.model_dump()
    bad_payload["context"]["round_wind"] = 0
    with self.assertRaises(ValidationError):
      GameState.model_validate(bad_payload)

    bad_phase = state.model_dump()
    bad_phase["context"]["phase"] = "unknown_phase"
    with self.assertRaises(ValidationError):
      GameState.model_validate(bad_phase)


class TestPromptsAndExamples(unittest.TestCase):
  """確認 `MAHJONG_INSTRUCTION` 內含完整規則且內嵌範例皆符合法規。"""

  def test_instruction_contains_core_protocol_and_valid_examples(self) -> None:
    self.assertIn("round_wind", MAHJONG_INSTRUCTION)
    self.assertIn("players[].discards", MAHJONG_INSTRUCTION)
    self.assertIn("Genbutsu", MAHJONG_INSTRUCTION)

    inputs = re.findall(r"^Input:\s*(\{.*\})$", MAHJONG_INSTRUCTION, re.M)
    outputs = re.findall(r"^Output:\s*(\{.*\})$", MAHJONG_INSTRUCTION, re.M)
    self.assertGreaterEqual(len(inputs), 3)
    self.assertEqual(len(inputs), len(outputs))

    for raw_in, raw_out in zip(inputs, outputs):
      state = GameState.model_validate_json(raw_in)
      decision = parse_decision_text(raw_out)
      self.assertIsNotNone(decision)
      self.assertTrue(is_legal_decision(decision, state))


class TestDecisionGuardrailsAndCallbacks(unittest.TestCase):
  """測試決策解析、合法性驗證、確定性修復與 ADK 回呼行為。"""

  def test_parse_decision_text_variants(self) -> None:
    self.assertEqual(
        parse_decision_text('{"action": "discard", "card": 34}'),
        MahjongDecision(action="discard", card=34),
    )
    self.assertEqual(
        parse_decision_text('```json\n{"action": "win"}\n```'),
        MahjongDecision(action="win"),
    )
    self.assertEqual(
        parse_decision_text('```\n{"action": "pass"}\n```'),
        MahjongDecision(action="pass"),
    )
    self.assertEqual(
        parse_decision_text(
            'Best move is {"action": "eat", "card": 3, "meld_cards": [1, 2]}!'
        ),
        MahjongDecision(action="eat", card=3, meld_cards=[1, 2]),
    )
    self.assertEqual(
        strip_markdown_fences('```JSON\n{"action":"pass"}\n```'),
        '{"action":"pass"}',
    )
    self.assertIsNone(parse_decision_text("not json at all"))
    self.assertIsNone(parse_decision_text('{"action": "invalid"}'))
    self.assertIsNone(parse_decision_text(""))

  def test_discard_phase_legal_actions(self) -> None:
    state = _make_state(
        phase="discard",
        new_card=25,
        hand=[1, 2, 3, 11, 12, 13, 21, 22, 23, 31, 31, 31, 41, 41, 42, 42],
        can_discard=True,
        can_win=True,
        can_kang=True,
    )
    # 打出手牌既有牌
    d_hand = validate_or_repair_decision(
        MahjongDecision(action="discard", card=42), state
    )
    self.assertEqual(d_hand, MahjongDecision(action="discard", card=42))

    # 摸切剛摸進的 new_card
    d_drawn = validate_or_repair_decision(
        MahjongDecision(action="discard", card=25), state
    )
    self.assertEqual(d_drawn, MahjongDecision(action="discard", card=25))

    # 合法胡牌與暗槓
    d_win = validate_or_repair_decision(MahjongDecision(action="win"), state)
    self.assertEqual(d_win, MahjongDecision(action="win"))

    d_kang = validate_or_repair_decision(
        MahjongDecision(action="kang", card=31), state
    )
    self.assertEqual(d_kang, MahjongDecision(action="kang", card=31))

  def test_discard_phase_repairs_hallucinated_and_illegal_moves(self) -> None:
    # 含有客風 34、門/圈風 31、中 41 孤張：應優先捨出客風 34
    state = _make_state(
        phase="discard",
        round_wind=1,
        my_seat=1,
        new_card=5,
        hand=[1, 2, 3, 11, 12, 13, 22, 23, 24, 31, 34, 41, 6, 7, 8],
        can_discard=True,
        can_win=False,
        can_kang=False,
    )

    # 1. 幻覺出牌（手牌中沒有 29）-> 自動修復為孤張字牌 34
    repaired = validate_or_repair_decision(
        MahjongDecision(action="discard", card=29), state
    )
    self.assertEqual(repaired, MahjongDecision(action="discard", card=34))

    # 2. 錯誤階段動作（pass / eat / pong / 非法 win / 非法 kang）-> 自動修復為 34
    for bad in (
        MahjongDecision(action="pass"),
        MahjongDecision(action="eat", card=5, meld_cards=[6, 7]),
        MahjongDecision(action="pong", card=5),
        MahjongDecision(action="win"),
        MahjongDecision(action="kang", card=1),
        None,
    ):
      fixed = validate_or_repair_decision(bad, state)
      self.assertEqual(fixed, MahjongDecision(action="discard", card=34))

  def test_heuristic_discard_priority_hierarchy(self) -> None:
    # 層級 1：孤張字牌優先於孤張么九與中張
    s_honor = _make_state(
        phase="discard",
        new_card=5,
        hand=[1, 11, 12, 13, 25, 33, 41, 41],
        can_discard=True,
    )
    self.assertEqual(choose_heuristic_discard(s_honor), 33)

    # 層級 2：無孤張字牌時優先孤張么九 (1) 勝於孤張中張 (25)
    s_term = _make_state(
        phase="discard",
        new_card=14,
        hand=[1, 11, 12, 13, 25, 41, 41],
        can_discard=True,
    )
    self.assertEqual(choose_heuristic_discard(s_term), 1)

    # 層級 3：無孤張字牌與么九時選孤張中張 (25)
    s_simple = _make_state(
        phase="discard",
        new_card=14,
        hand=[11, 12, 13, 25, 41, 41],
        can_discard=True,
    )
    self.assertEqual(choose_heuristic_discard(s_simple), 25)

    # 層級 4：所有牌皆成對/相連時退回摸切 new_card (14)
    s_connected = _make_state(
        phase="discard",
        new_card=14,
        hand=[11, 12, 13, 22, 22, 41, 41],
        can_discard=True,
    )
    self.assertEqual(choose_heuristic_discard(s_connected), 14)

    # 層級 5：若 new_card 無效則退回手牌最後一張 (41)
    s_last = _make_state(
        phase="discard",
        new_card=0,
        hand=[11, 12, 13, 22, 22, 41, 41],
        can_discard=True,
    )
    self.assertEqual(choose_heuristic_discard(s_last), 41)

  def test_claim_phase_legal_and_illegal_cases(self) -> None:
    state = _make_state(
        phase="claim",
        new_card=23,
        from_seat=4,
        hand=[21, 22, 23, 23, 24, 25, 41, 41],
        can_eat=True,
        can_pong=True,
        can_kang=False,
        can_win=False,
    )

    # 合法吃、碰、過
    self.assertEqual(
        validate_or_repair_decision(
            MahjongDecision(action="eat", card=23, meld_cards=[21, 22]), state
        ),
        MahjongDecision(action="eat", card=23, meld_cards=[21, 22]),
    )
    self.assertEqual(
        validate_or_repair_decision(
            MahjongDecision(action="pong", card=23, meld_cards=[23, 23]), state
        ),
        MahjongDecision(action="pong", card=23, meld_cards=[23, 23]),
    )
    self.assertEqual(
        validate_or_repair_decision(MahjongDecision(action="pass"), state),
        MahjongDecision(action="pass"),
    )

    # 非法動作：無旗標的 win/kang、claim 階段 discard、畸形/不存在手牌/跨花色吃牌、None
    illegal_decisions = [
        MahjongDecision(action="win"),
        MahjongDecision(action="kang", card=23),
        MahjongDecision(action="discard", card=21),
        MahjongDecision(action="eat", card=23, meld_cards=[21, 25]),  # 不連續
        MahjongDecision(action="eat", card=23, meld_cards=[11, 12]),  # 跨花色
        MahjongDecision(action="eat", card=23, meld_cards=[22, 29]),  # 缺牌
        MahjongDecision(action="eat", card=23, meld_cards=[21]),  # 缺一張
        MahjongDecision(action="eat", card=24, meld_cards=[21, 22]),  # 錯目標牌
        MahjongDecision(action="pong", card=41),  # 錯目標牌
        None,
    ]
    for bad in illegal_decisions:
      repaired = validate_or_repair_decision(bad, state)
      self.assertEqual(repaired, MahjongDecision(action="pass"))

    # can_eat=False 時即使手牌有搭子也必須修復為 pass
    no_eat_state = _make_state(
        phase="claim",
        new_card=23,
        from_seat=2,
        hand=[21, 22, 24, 25],
        can_eat=False,
    )
    self.assertEqual(
        validate_or_repair_decision(
            MahjongDecision(action="eat", card=23, meld_cards=[21, 22]),
            no_eat_state,
        ),
        MahjongDecision(action="pass"),
    )

  def test_callback_signatures_match_adk_requirements(self) -> None:
    before_params = list(
        inspect.signature(capture_game_state_callback).parameters.keys()
    )
    after_params = list(
        inspect.signature(validate_and_repair_decision_callback).parameters.keys()
    )
    self.assertEqual(before_params, ["callback_context", "llm_request"])
    self.assertEqual(after_params, ["callback_context", "llm_response"])

  def test_callbacks_preserve_thought_part_and_repair_decision_part(
      self,
  ) -> None:
    state = _make_state(
        phase="discard",
        new_card=15,
        hand=[1, 2, 3, 11, 12, 13, 21, 22, 23, 34, 41, 41],
        can_discard=True,
    )
    ctx = SimpleNamespace(state={})
    llm_request = SimpleNamespace(
        contents=[
            SimpleNamespace(
                role="user",
                parts=[SimpleNamespace(text=state.model_dump_json(), thought=False)],
            )
        ]
    )

    before_result = capture_game_state_callback(
        callback_context=ctx, llm_request=llm_request
    )
    self.assertIsNone(before_result)
    self.assertIsInstance(ctx.state[STATE_KEY_GAME_STATE], dict)

    # 模擬 Gemini 回傳 [thought_part, fenced_hallucinated_json]
    thought_part = SimpleNamespace(
        text="Internal reasoning: checking hand efficiency...", thought=True
    )
    decision_part = SimpleNamespace(
        text='```json\n{"action": "discard", "card": 29, "meld_cards": null}\n```',
        thought=False,
    )
    llm_response = SimpleNamespace(
        partial=False,
        error_code=None,
        content=SimpleNamespace(parts=[thought_part, decision_part]),
    )

    updated = validate_and_repair_decision_callback(
        callback_context=ctx, llm_response=llm_response
    )
    self.assertIs(updated, llm_response)
    # 思考片段必須完整保留不被修改
    self.assertEqual(
        thought_part.text, "Internal reasoning: checking hand efficiency..."
    )
    self.assertTrue(thought_part.thought)
    # 幻覺的 29 應修復為孤張字牌 34，且輸出無 markdown、無 null 的精簡 JSON
    self.assertEqual(decision_part.text, '{"action":"discard","card":34}')

  def test_after_callback_skips_partial_and_error_and_handles_thought_only(
      self,
  ) -> None:
    state = _make_state(
        phase="claim", new_card=41, from_seat=2, hand=[1, 2, 3], can_pong=False
    )
    ctx = SimpleNamespace(state={STATE_KEY_GAME_STATE: state.model_dump()})

    # 串流部分片段不應被修改
    partial_part = SimpleNamespace(text='{"action": "dis', thought=False)
    partial_resp = SimpleNamespace(
        partial=True,
        error_code=None,
        content=SimpleNamespace(parts=[partial_part]),
    )
    self.assertIsNone(
        validate_and_repair_decision_callback(
            callback_context=ctx, llm_response=partial_resp
        )
    )
    self.assertEqual(partial_part.text, '{"action": "dis')

    # API 錯誤回應直接跳過
    err_resp = SimpleNamespace(
        partial=False,
        error_code="RESOURCE_EXHAUSTED",
        content=SimpleNamespace(parts=[]),
    )
    self.assertIsNone(
        validate_and_repair_decision_callback(
            callback_context=ctx, llm_response=err_resp
        )
    )

    # 若僅有 thought 片段無文字決策，應補上合法修復決策
    thought_only = SimpleNamespace(text="Ran out of tokens...", thought=True)
    thought_only_resp = SimpleNamespace(
        partial=False,
        error_code=None,
        content=SimpleNamespace(parts=[thought_only]),
    )
    res = validate_and_repair_decision_callback(
        callback_context=ctx, llm_response=thought_only_resp
    )
    self.assertIs(res, thought_only_resp)
    self.assertEqual(len(thought_only_resp.content.parts), 2)
    self.assertTrue(thought_only_resp.content.parts[0].thought)
    self.assertEqual(thought_only_resp.content.parts[1].text, '{"action":"pass"}')

  def test_before_callback_clears_state_on_non_json_and_never_raises(
      self,
  ) -> None:
    ctx = SimpleNamespace(state={STATE_KEY_GAME_STATE: {"stale": True}})
    non_json_req = SimpleNamespace(
        contents=[
            SimpleNamespace(
                role="user", parts=[SimpleNamespace(text="Hello agent!")]
            )
        ]
    )
    self.assertIsNone(
        capture_game_state_callback(
            callback_context=ctx, llm_request=non_json_req
        )
    )
    self.assertIsNone(ctx.state[STATE_KEY_GAME_STATE])

    # 傳入 None 不應拋出例外
    self.assertIsNone(
        capture_game_state_callback(callback_context=None, llm_request=None)
    )


class TestEvalsetRegression(unittest.TestCase):
  """驗證全部 6 份既有 `agent/sample/*.evalset.json` 評測集皆合法且相容。"""

  def test_all_sample_evalsets_parse_and_pass_legality_validation(self) -> None:
    sample_dir = _REPO_ROOT / "agent" / "sample"
    evalset_files = sorted(sample_dir.glob("*.evalset.json"))
    self.assertEqual(
        len(evalset_files),
        6,
        f"Expected 6 evalset files under {sample_dir}, found {len(evalset_files)}",
    )

    for eval_path in evalset_files:
      with self.subTest(evalset=eval_path.name):
        data = json.loads(eval_path.read_text(encoding="utf-8"))
        self.assertIn("eval_cases", data)
        self.assertGreater(len(data["eval_cases"]), 0)

        for case in data["eval_cases"]:
          for turn in case["conversation"]:
            user_text = turn["user_content"]["parts"][0]["text"]
            expected_text = turn["final_response"]["parts"][0]["text"]

            state = GameState.model_validate_json(user_text)
            expected_decision = parse_decision_text(expected_text)
            self.assertIsNotNone(expected_decision)
            assert expected_decision is not None

            self.assertTrue(
                is_legal_decision(expected_decision, state),
                f"{eval_path.name} expected decision {expected_decision} was illegal",
            )
            validated = validate_or_repair_decision(expected_decision, state)
            self.assertEqual(validated, expected_decision)
            # 驗證輸出為精簡 JSON 且不含 null
            compact = validated.to_compact_json()
            self.assertEqual(json.loads(compact), json.loads(expected_text))
            self.assertNotIn("null", compact)


class TestAgentAndAppConstruction(unittest.TestCase):
  """測試 `agent/agent.py` 與 `agent/__init__.py` 的 ADK 建構與匯出。"""

  def test_build_root_agent_and_app_wiring(self) -> None:
    try:
      import google.adk  # noqa: F401
      has_real_adk = True
    except ModuleNotFoundError:
      has_real_adk = False

    if has_real_adk:
      import agent as agent_pkg  # pylint: disable=import-outside-toplevel

      self.assertEqual(agent_pkg.root_agent.name, "QK_Agent")
      self.assertEqual(agent_pkg.root_agent.output_schema, MahjongDecision)
      self.assertIs(
          agent_pkg.root_agent.before_model_callback,
          capture_game_state_callback,
      )
      self.assertIs(
          agent_pkg.root_agent.after_model_callback,
          validate_and_repair_decision_callback,
      )
      self.assertIsNotNone(agent_pkg.app)
      self.assertEqual(agent_pkg.app.name, "agent")

      custom_cfg = AgentConfig(
          model="gemini-3-flash-preview",
          thinking_level="LOW",
          include_thoughts=True,
          temperature=0.1,
          max_output_tokens=1024,
          compaction_interval=6,
          compaction_overlap=2,
          git_hash="real999",
      )
      custom_agent = agent_pkg.build_root_agent(custom_cfg)
      self.assertEqual(custom_agent.name, "QK_Agent")
      self.assertIn("[real999]", custom_agent.description)
      custom_app = agent_pkg.build_app(custom_agent, custom_cfg)
      self.assertIsNotNone(custom_app)
      self.assertEqual(custom_app.name, "agent")
      return

    # 本地未安裝 google-adk 時，以輕量 mock 驗證真實參數傳遞與容器接線
    class FakeThinkingLevel(Enum):
      MINIMAL = "MINIMAL"
      LOW = "LOW"

    class FakeThinkingConfig:
      def __init__(self, **kwargs):
        self.kwargs = kwargs

    class FakeGenerateContentConfig:
      def __init__(self, **kwargs):
        self.kwargs = kwargs

    class FakeBuiltInPlanner:
      def __init__(self, *, thinking_config):
        self.thinking_config = thinking_config

    class FakeLlmAgent:
      def __init__(self, **kwargs):
        self.kwargs = kwargs
        self.name = kwargs["name"]
        self.model = kwargs["model"]
        self.description = kwargs["description"]
        self.output_schema = kwargs["output_schema"]
        self.planner = kwargs["planner"]
        self.generate_content_config = kwargs["generate_content_config"]
        self.before_model_callback = kwargs["before_model_callback"]
        self.after_model_callback = kwargs["after_model_callback"]

    class FakeEventsCompactionConfig:
      def __init__(self, *, compaction_interval, overlap_size):
        self.compaction_interval = compaction_interval
        self.overlap_size = overlap_size

    class FakeApp:
      def __init__(self, *, name, root_agent, events_compaction_config=None):
        self.name = name
        self.root_agent = root_agent
        self.events_compaction_config = events_compaction_config

    google_mod = ModuleType("google")
    adk_mod = ModuleType("google.adk")
    adk_agents_mod = ModuleType("google.adk.agents")
    adk_agents_mod.LlmAgent = FakeLlmAgent  # type: ignore[attr-defined]
    adk_planners_mod = ModuleType("google.adk.planners")
    adk_planners_mod.BuiltInPlanner = FakeBuiltInPlanner  # type: ignore[attr-defined]
    adk_apps_mod = ModuleType("google.adk.apps")
    adk_apps_mod.App = FakeApp  # type: ignore[attr-defined]
    adk_apps_mod.EventsCompactionConfig = FakeEventsCompactionConfig  # type: ignore[attr-defined]
    genai_mod = ModuleType("google.genai")
    genai_types_mod = ModuleType("google.genai.types")
    genai_types_mod.ThinkingLevel = FakeThinkingLevel  # type: ignore[attr-defined]
    genai_types_mod.ThinkingConfig = FakeThinkingConfig  # type: ignore[attr-defined]
    genai_types_mod.GenerateContentConfig = FakeGenerateContentConfig  # type: ignore[attr-defined]
    genai_mod.types = genai_types_mod  # type: ignore[attr-defined]

    stub_modules = {
        "google": google_mod,
        "google.adk": adk_mod,
        "google.adk.agents": adk_agents_mod,
        "google.adk.planners": adk_planners_mod,
        "google.adk.apps": adk_apps_mod,
        "google.genai": genai_mod,
        "google.genai.types": genai_types_mod,
    }

    saved_agent_mod = sys.modules.pop("agent.agent", None)
    try:
      with mock.patch.dict(sys.modules, stub_modules):
        agent_mod = importlib.import_module("agent.agent")
        custom_cfg = AgentConfig(
            model="gemini-3-flash-preview",
            thinking_level="LOW",
            include_thoughts=True,
            temperature=0.1,
            max_output_tokens=1024,
            compaction_interval=6,
            compaction_overlap=2,
            git_hash="test999",
        )
        built_agent = agent_mod.build_root_agent(custom_cfg)
        built_app = agent_mod.build_app(built_agent, custom_cfg)

        self.assertEqual(built_agent.name, "QK_Agent")
        self.assertEqual(built_agent.model, "gemini-3-flash-preview")
        self.assertIn("[test999]", built_agent.description)
        self.assertIs(built_agent.output_schema, MahjongDecision)
        self.assertIs(
            built_agent.planner.thinking_config.kwargs["thinking_level"],
            FakeThinkingLevel.LOW,
        )
        self.assertTrue(
            built_agent.planner.thinking_config.kwargs["include_thoughts"]
        )
        self.assertAlmostEqual(
            built_agent.generate_content_config.kwargs["temperature"], 0.1
        )
        self.assertEqual(
            built_agent.generate_content_config.kwargs["max_output_tokens"],
            1024,
        )
        self.assertIs(
            built_agent.before_model_callback, capture_game_state_callback
        )
        self.assertIs(
            built_agent.after_model_callback,
            validate_and_repair_decision_callback,
        )

        self.assertEqual(built_app.name, "agent")
        self.assertIs(built_app.root_agent, built_agent)
        self.assertEqual(
            built_app.events_compaction_config.compaction_interval, 6
        )
        self.assertEqual(built_app.events_compaction_config.overlap_size, 2)

        # 驗證套件根層延遲匯出
        import agent as agent_pkg  # pylint: disable=import-outside-toplevel

        self.assertIs(agent_pkg.root_agent, agent_mod.root_agent)
        self.assertIs(agent_pkg.app, agent_mod.app)
        self.assertIs(agent_pkg.build_root_agent, agent_mod.build_root_agent)
        self.assertIs(agent_pkg.AgentConfig, AgentConfig)
        self.assertIs(agent_pkg.resolve_git_hash, resolve_git_hash)
    finally:
      sys.modules.pop("agent.agent", None)
      if saved_agent_mod is not None:
        sys.modules["agent.agent"] = saved_agent_mod

  def test_app_import_fallback_via_google_adk_apps_app(self) -> None:
    """驗證當 App / EventsCompactionConfig 位於 google.adk.apps.app 時仍可正常載入。"""
    try:
      import google.adk  # noqa: F401
      return
    except ModuleNotFoundError:
      pass

    class FakeThinkingConfig:
      def __init__(self, **kwargs):
        self.kwargs = kwargs

    class FakeGenerateContentConfig:
      def __init__(self, **kwargs):
        self.kwargs = kwargs

    class FakeBuiltInPlanner:
      def __init__(self, *, thinking_config):
        self.thinking_config = thinking_config

    class FakeLlmAgent:
      def __init__(self, **kwargs):
        self.name = kwargs["name"]

    class FakeEventsCompactionConfig:
      def __init__(self, *, compaction_interval, overlap_size):
        self.compaction_interval = compaction_interval
        self.overlap_size = overlap_size

    class FakeApp:
      def __init__(self, *, name, root_agent, events_compaction_config=None):
        self.name = name
        self.root_agent = root_agent
        self.events_compaction_config = events_compaction_config

    google_mod = ModuleType("google")
    adk_mod = ModuleType("google.adk")
    adk_agents_mod = ModuleType("google.adk.agents")
    adk_agents_mod.LlmAgent = FakeLlmAgent  # type: ignore[attr-defined]
    adk_planners_mod = ModuleType("google.adk.planners")
    adk_planners_mod.BuiltInPlanner = FakeBuiltInPlanner  # type: ignore[attr-defined]
    # 刻意讓 google.adk.apps 不直接匯出 App，迫使退回 google.adk.apps.app
    adk_apps_pkg = ModuleType("google.adk.apps")
    adk_apps_app_mod = ModuleType("google.adk.apps.app")
    adk_apps_app_mod.App = FakeApp  # type: ignore[attr-defined]
    adk_apps_app_mod.EventsCompactionConfig = FakeEventsCompactionConfig  # type: ignore[attr-defined]
    genai_mod = ModuleType("google.genai")
    genai_types_mod = ModuleType("google.genai.types")
    genai_types_mod.ThinkingConfig = FakeThinkingConfig  # type: ignore[attr-defined]
    genai_types_mod.GenerateContentConfig = FakeGenerateContentConfig  # type: ignore[attr-defined]
    genai_mod.types = genai_types_mod  # type: ignore[attr-defined]

    stub_modules = {
        "google": google_mod,
        "google.adk": adk_mod,
        "google.adk.agents": adk_agents_mod,
        "google.adk.planners": adk_planners_mod,
        "google.adk.apps": adk_apps_pkg,
        "google.adk.apps.app": adk_apps_app_mod,
        "google.genai": genai_mod,
        "google.genai.types": genai_types_mod,
    }

    saved_agent_mod = sys.modules.pop("agent.agent", None)
    try:
      with mock.patch.dict(sys.modules, stub_modules):
        agent_mod = importlib.import_module("agent.agent")
        self.assertIsNotNone(agent_mod.app)
        self.assertEqual(agent_mod.app.name, "agent")
        self.assertIs(agent_mod.app.root_agent, agent_mod.root_agent)
        self.assertEqual(
            agent_mod.app.events_compaction_config.compaction_interval, 6
        )
        self.assertEqual(
            agent_mod.app.events_compaction_config.overlap_size, 2
        )
    finally:
      sys.modules.pop("agent.agent", None)
      if saved_agent_mod is not None:
        sys.modules["agent.agent"] = saved_agent_mod


if __name__ == "__main__":
  unittest.main()
