"""QKMJ AI Agent 的 ADK 模型防護回呼 (Guardrail Callbacks) 與決策修復模組。

提供：
1. `capture_game_state_callback` (`before_model_callback`)：
   擷取最新使用者局勢 JSON 並儲存至 `callback_context.state["current_game_state"]`。
2. `validate_and_repair_decision_callback` (`after_model_callback`)：
   略過 Gemini 思考片段 (`thought=True`)，驗證模型輸出的實體合法性，
   於幻覺出牌、非法副露或格式錯誤時進行確定性修復，並正規化為精簡單行 JSON。
3. 獨立純函式 (`parse_decision_text`、`is_legal_decision`、`validate_or_repair_decision`、
   `choose_heuristic_discard`)，便於完全離線的單元測試。
"""

from __future__ import annotations

from collections import Counter
import json
import logging
import re
from types import SimpleNamespace
from typing import Any, Optional

from .schemas import (
    DRAGON_TILES,
    GameState,
    MahjongDecision,
    ValidationError,
    is_honor_tile,
    is_suit_tile,
    is_terminal_tile,
    is_valid_eat_meld,
    is_valid_tile,
)

logger = logging.getLogger(__name__)

STATE_KEY_GAME_STATE = "current_game_state"

_FENCE_BLOCK_RE = re.compile(
    r"```(?:json)?\s*(.*?)\s*```", re.IGNORECASE | re.DOTALL
)
_LEADING_FENCE_RE = re.compile(r"^\s*```(?:json)?\s*", re.IGNORECASE)
_TRAILING_FENCE_RE = re.compile(r"\s*```\s*$")


def strip_markdown_fences(text: str) -> str:
  """移除字串前後空白與可選的 Markdown 程式碼圍欄（```json ... ```）。"""
  cleaned = text.strip()
  if cleaned.startswith("```"):
    cleaned = _LEADING_FENCE_RE.sub("", cleaned, count=1)
    cleaned = _TRAILING_FENCE_RE.sub("", cleaned, count=1)
  return cleaned.strip()


def parse_decision_text(text: Optional[str]) -> Optional[MahjongDecision]:
  """從原始文字或含 Markdown 圍欄的回覆中解析 `MahjongDecision`。"""
  if not isinstance(text, str) or not text.strip():
    return None

  cleaned = strip_markdown_fences(text)
  try:
    return MahjongDecision.model_validate_json(cleaned)
  except (ValidationError, ValueError, TypeError):
    pass

  # 嘗試從內嵌的 Markdown 程式碼區塊解析
  for match in _FENCE_BLOCK_RE.finditer(text):
    inner = match.group(1).strip()
    if not inner:
      continue
    try:
      return MahjongDecision.model_validate_json(inner)
    except (ValidationError, ValueError, TypeError):
      continue

  # 最後掃描文字中的 JSON 物件，找出含有效 action 欄位的決策物件
  decoder = json.JSONDecoder()
  search_pos = 0
  while search_pos < len(cleaned):
    brace_idx = cleaned.find("{", search_pos)
    if brace_idx < 0:
      break
    try:
      candidate, end_idx = decoder.raw_decode(cleaned, brace_idx)
    except json.JSONDecodeError:
      search_pos = brace_idx + 1
      continue
    if isinstance(candidate, dict) and "action" in candidate:
      try:
        return MahjongDecision.model_validate(candidate)
      except (ValidationError, ValueError, TypeError):
        pass
    search_pos = max(brace_idx + 1, end_idx)

  return None


def _has_suit_neighbor(
    tile: int, counts: Counter[int], *, max_distance: int
) -> bool:
  """檢查同花色牌在指定距離內是否存在鄰牌（排除自身）。"""
  if not is_suit_tile(tile):
    return False
  suit = tile // 10
  for delta in range(1, max_distance + 1):
    lower = tile - delta
    upper = tile + delta
    if is_suit_tile(lower) and lower // 10 == suit and counts[lower] > 0:
      return True
    if is_suit_tile(upper) and upper // 10 == suit and counts[upper] > 0:
      return True
  return False


def choose_heuristic_discard(state: GameState) -> Optional[int]:
  """在 `discard` 階段以確定性啟發規則選出最佳合法打牌。

  排序優先級：
  1. 孤張字牌（客風優先於圈風/門風，其次三元牌）
  2. 孤張么九數牌（無距離 2 鄰牌優先，其次無緊鄰牌）
  3. 孤張中張數牌 2-8（無距離 2 鄰牌優先，其次無緊鄰牌）
  4. 剛摸進的 `event.new_card`（安全摸切）
  5. 手牌最後一張合法牌
  """
  my_hand = [tile for tile in state.get_my_hand() if is_valid_tile(tile)]
  new_card = (
      state.event.new_card if is_valid_tile(state.event.new_card) else None
  )

  full_hand = list(my_hand)
  if new_card is not None:
    full_hand.append(new_card)
  if not full_hand:
    return None

  counts = Counter(full_hand)
  unique_tiles = sorted(counts.keys())

  round_wind_tile = 30 + state.context.round_wind
  seat_wind_tile = 30 + state.context.my_seat
  value_winds = {round_wind_tile, seat_wind_tile}

  # 1. 孤張字牌（僅有 1 張的風牌或三元牌）
  isolated_honors = [
      tile for tile in unique_tiles if is_honor_tile(tile) and counts[tile] == 1
  ]
  if isolated_honors:
    isolated_honors.sort(
        key=lambda t: (
            1 if t in DRAGON_TILES else 0,
            1 if t in value_winds else 0,
            t,
        )
    )
    return isolated_honors[0]

  # 2. 孤張么九數牌（先找完全孤立，再找無緊鄰牌）
  strict_terminals = [
      tile
      for tile in unique_tiles
      if is_terminal_tile(tile)
      and counts[tile] == 1
      and not _has_suit_neighbor(tile, counts, max_distance=2)
  ]
  if strict_terminals:
    return strict_terminals[0]

  loose_terminals = [
      tile
      for tile in unique_tiles
      if is_terminal_tile(tile)
      and counts[tile] == 1
      and not _has_suit_neighbor(tile, counts, max_distance=1)
  ]
  if loose_terminals:
    return loose_terminals[0]

  # 3. 孤張中張數牌 2-8（先找完全孤立，再找無緊鄰牌）
  strict_simples = [
      tile
      for tile in unique_tiles
      if is_suit_tile(tile)
      and not is_terminal_tile(tile)
      and counts[tile] == 1
      and not _has_suit_neighbor(tile, counts, max_distance=2)
  ]
  if strict_simples:
    return strict_simples[0]

  loose_simples = [
      tile
      for tile in unique_tiles
      if is_suit_tile(tile)
      and not is_terminal_tile(tile)
      and counts[tile] == 1
      and not _has_suit_neighbor(tile, counts, max_distance=1)
  ]
  if loose_simples:
    return loose_simples[0]

  # 4. 退回剛摸進的牌（摸切）
  if new_card is not None:
    return new_card

  # 5. 最終退回手牌最後一張
  return my_hand[-1] if my_hand else full_hand[-1]


def is_legal_decision(
    decision: Optional[MahjongDecision],
    state: GameState,
) -> bool:
  """檢查決策在當前 `GameState` 階段與牌面下是否實體合法。"""
  if decision is None:
    return False

  phase = state.context.phase
  legal = state.legal_actions
  my_hand = state.get_my_hand()
  new_card = state.event.new_card

  if phase == "discard":
    if decision.action == "win":
      return legal.can_win
    if decision.action == "kang":
      return legal.can_kang and (
          decision.card is None or is_valid_tile(decision.card)
      )
    if decision.action == "discard":
      if not is_valid_tile(decision.card):
        return False
      if my_hand:
        return decision.card in state.get_discardable_tiles()
      if is_valid_tile(new_card):
        return decision.card == new_card
      return True
    # eat / pong / pass 在 discard 階段皆屬非法動作
    return False

  # phase == "claim"
  if decision.action == "pass":
    return True
  if decision.action == "win":
    return legal.can_win
  if decision.action == "kang":
    return legal.can_kang and (
        decision.card is None
        or not is_valid_tile(new_card)
        or decision.card == new_card
    )
  if decision.action == "pong":
    return legal.can_pong and (
        decision.card is None
        or not is_valid_tile(new_card)
        or decision.card == new_card
    )
  if decision.action == "eat":
    if not legal.can_eat:
      return False
    if (
        decision.card is not None
        and is_valid_tile(new_card)
        and decision.card != new_card
    ):
      return False
    return is_valid_eat_meld(new_card, decision.meld_cards, my_hand)

  # discard 在 claim 階段屬非法動作
  return False


def _normalize_decision(
    decision: MahjongDecision,
    state: Optional[GameState],
) -> MahjongDecision:
  """依動作類型清理無關欄位，確保序列化後維持精簡標準格式。"""
  if decision.action in ("win", "pass"):
    return MahjongDecision(action=decision.action)

  if decision.action == "discard":
    return MahjongDecision(action="discard", card=decision.card)

  if decision.action == "eat":
    card = decision.card
    if card is None and state is not None and is_valid_tile(state.event.new_card):
      card = state.event.new_card
    meld_cards = (
        list(decision.meld_cards) if decision.meld_cards is not None else None
    )
    return MahjongDecision(action="eat", card=card, meld_cards=meld_cards)

  # pong / kang 保留既有合法 card 與 meld_cards；僅於 claim 階段保留原欄位，
  # 避免在 discard 階段暗槓時誤將新摸進的牌覆蓋為槓牌。
  meld_cards = (
      list(decision.meld_cards) if decision.meld_cards is not None else None
  )
  return MahjongDecision(
      action=decision.action, card=decision.card, meld_cards=meld_cards
  )


def validate_or_repair_decision(
    decision: Optional[MahjongDecision],
    state: Optional[GameState],
) -> MahjongDecision:
  """驗證決策合法性，若非法或無法解析則確定性修復為最佳合法動作。"""
  if state is None:
    if decision is not None:
      return _normalize_decision(decision, None)
    return MahjongDecision(action="pass")

  if decision is not None and is_legal_decision(decision, state):
    return _normalize_decision(decision, state)

  if state.context.phase == "discard":
    fallback_card = choose_heuristic_discard(state)
    if fallback_card is not None:
      return MahjongDecision(action="discard", card=fallback_card)
    return MahjongDecision(action="pass")

  return MahjongDecision(action="pass")


def _extract_latest_user_text(llm_request: Any) -> Optional[str]:
  """從 ADK `LlmRequest.contents` 擷取最新一則使用者文字內容。"""
  contents = getattr(llm_request, "contents", None)
  if not contents:
    return None

  for content in reversed(contents):
    role = getattr(content, "role", None)
    if role not in (None, "user"):
      continue
    parts = getattr(content, "parts", None)
    if not parts:
      continue
    for part in reversed(parts):
      if getattr(part, "thought", False):
        continue
      text = getattr(part, "text", None)
      if isinstance(text, str) and text.strip():
        return text
  return None


def _build_text_part(text: str) -> Any:
  """建立新的文字 `Part` 物件；若未安裝 `google.genai` 則退回輕量物件。"""
  try:
    from google.genai import types  # pylint: disable=import-outside-toplevel

    return types.Part(text=text)
  except ImportError:
    return SimpleNamespace(text=text, thought=False)


def capture_game_state_callback(
    callback_context: Any,
    llm_request: Any,
) -> None:
  """ADK `before_model_callback`：解析使用者局勢 JSON 並寫入會話狀態。

  嚴格使用 ADK 規定的參數名稱 `callback_context` 與 `llm_request`，
  且保證輕量、永不拋出例外並回傳 `None` 讓模型正常推論。
  """
  try:
    state_store = getattr(callback_context, "state", None)
    if state_store is None:
      return None

    user_text = _extract_latest_user_text(llm_request)
    if not user_text:
      state_store[STATE_KEY_GAME_STATE] = None
      return None

    cleaned = strip_markdown_fences(user_text)
    game_state = GameState.model_validate_json(cleaned)
    state_store[STATE_KEY_GAME_STATE] = game_state.model_dump()
  except Exception as exc:  # pylint: disable=broad-exception-caught
    logger.debug("Skipping game state capture for non-JSON input: %s", exc)
    state_store = getattr(callback_context, "state", None)
    if state_store is not None:
      try:
        state_store[STATE_KEY_GAME_STATE] = None
      except Exception:  # pylint: disable=broad-exception-caught
        pass
  return None


def validate_and_repair_decision_callback(
    callback_context: Any,
    llm_response: Any,
) -> Any:
  """ADK `after_model_callback`：驗證並修復麻將決策，並正規化為精簡 JSON。

  - 嚴格使用 ADK 規定的參數名稱 `callback_context` 與 `llm_response`。
  - 跳過串流中的部分片段 (`partial=True`) 與錯誤回應 (`error_code`)。
  - 完整保留 `thought=True` 的模型推理片段不予更動。
  - 確保送往 `qkmjclient/ai_client.c` 的決策永遠合法且不含 `null` 或 Markdown 雜訊。
  """
  try:
    if llm_response is None:
      return None
    if getattr(llm_response, "partial", False):
      return None
    if getattr(llm_response, "error_code", None):
      return None

    content = getattr(llm_response, "content", None)
    parts = getattr(content, "parts", None)
    if content is None or parts is None:
      return None

    # 讀取由 before_model_callback 擷取之局勢狀態
    game_state: Optional[GameState] = None
    state_store = getattr(callback_context, "state", None)
    if state_store is not None:
      raw_state = state_store.get(STATE_KEY_GAME_STATE)
      if isinstance(raw_state, dict):
        try:
          game_state = GameState.model_validate(raw_state)
        except (ValidationError, ValueError, TypeError) as exc:
          logger.debug("Ignoring invalid cached game state: %s", exc)

    # 找出非思考片段中的決策文字（保留所有 thought=True 片段）
    non_thought_text_parts = [
        part
        for part in parts
        if not getattr(part, "thought", False)
        and isinstance(getattr(part, "text", None), str)
    ]

    target_part = None
    parsed_decision: Optional[MahjongDecision] = None
    for part in reversed(non_thought_text_parts):
      candidate = parse_decision_text(part.text)
      if candidate is not None:
        target_part = part
        parsed_decision = candidate
        break

    if target_part is None and non_thought_text_parts:
      target_part = non_thought_text_parts[-1]

    # 無局勢狀態時：若可解析為決策則正規化為精簡 JSON，否則保持原回覆（相容一般對話）
    if game_state is None:
      if parsed_decision is not None and target_part is not None:
        target_part.text = _normalize_decision(
            parsed_decision, None
        ).to_compact_json()
        return llm_response
      return None

    was_legal = parsed_decision is not None and is_legal_decision(
        parsed_decision, game_state
    )
    final_decision = validate_or_repair_decision(parsed_decision, game_state)
    compact_json = final_decision.to_compact_json()

    if not was_legal:
      logger.warning(
          "Repaired illegal/malformed AI decision (phase=%s, raw=%r) -> %s",
          game_state.context.phase,
          getattr(target_part, "text", None),
          compact_json,
      )

    if target_part is not None:
      target_part.text = compact_json
    else:
      # 若模型僅回傳思考片段而遺漏決策文字，補上修復後的精簡 JSON 片段
      parts.append(_build_text_part(compact_json))

    return llm_response
  except Exception as exc:  # pylint: disable=broad-exception-caught
    logger.exception("Unexpected error in decision guardrail callback: %s", exc)
    return None
