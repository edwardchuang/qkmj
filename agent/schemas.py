"""QKMJ 麻將領域模型 (Pydantic v2) 與牌張驗證工具。

定義與 `qkmjclient/ai_client.c` 100% 線路相容的輸入狀態 (`GameState`) 與
輸出決策 (`MahjongDecision`) 模型，並提供純函式麻將牌張合法性與吃牌組合檢查。
在安裝 Pydantic v2 的正式與 CI 環境中直接使用原生 `pydantic.BaseModel`；
若僅以標準函式庫執行離線測試，則自動啟用輕量相容層以維持一致驗證行為。
"""

from __future__ import annotations

import json
from typing import Any, Literal, Optional, Sequence, Union, get_args, get_origin, get_type_hints

try:
  from pydantic import BaseModel, ConfigDict, Field, ValidationError

  PYDANTIC_AVAILABLE = True
except ModuleNotFoundError:
  PYDANTIC_AVAILABLE = False

  class ValidationError(ValueError):
    """未安裝 Pydantic 時使用的相容驗證例外。"""

  def ConfigDict(**kwargs: Any) -> dict[str, Any]:
    """相容 `pydantic.ConfigDict` 的設定字典工廠函式。"""
    return dict(kwargs)

  _UNSET = object()

  class _FieldInfo:
    """輕量欄位中繼資料，保存預設值、邊界限制與說明文字。"""

    def __init__(
        self,
        default: Any = _UNSET,
        *,
        default_factory: Any = None,
        ge: Optional[int] = None,
        le: Optional[int] = None,
        description: Optional[str] = None,
    ) -> None:
      self.default = default
      self.default_factory = default_factory
      self.ge = ge
      self.le = le
      self.description = description

  def Field(  # pylint: disable=invalid-name
      default: Any = ...,
      *,
      default_factory: Any = None,
      ge: Optional[int] = None,
      le: Optional[int] = None,
      description: Optional[str] = None,
  ) -> Any:
    """相容 `pydantic.Field` 的輕量欄位定義函式。"""
    actual_default = _UNSET if default is ... else default
    return _FieldInfo(
        default=actual_default,
        default_factory=default_factory,
        ge=ge,
        le=le,
        description=description,
    )

  def _coerce_value(
      field_name: str,
      value: Any,
      annotation: Any,
      field_info: Optional[_FieldInfo] = None,
  ) -> Any:
    """依型別註記進行嚴格驗證與巢狀模型轉換。"""
    origin = get_origin(annotation)
    args = get_args(annotation)

    if origin is Union:
      non_none = [arg for arg in args if arg is not type(None)]
      if value is None:
        if type(None) in args:
          return None
        raise ValidationError(f"Field '{field_name}' cannot be None")
      if len(non_none) == 1:
        return _coerce_value(field_name, value, non_none[0], field_info)

    if origin is Literal:
      if value not in args:
        raise ValidationError(
            f"Field '{field_name}' must be one of {args!r}, got {value!r}"
        )
      return value

    if origin is list:
      if not isinstance(value, list):
        raise ValidationError(
            f"Field '{field_name}' must be a list, got {type(value).__name__}"
        )
      item_type = args[0] if args else Any
      return [
          _coerce_value(f"{field_name}[{idx}]", item, item_type)
          for idx, item in enumerate(value)
      ]

    if isinstance(annotation, type) and issubclass(annotation, BaseModel):
      if isinstance(value, annotation):
        return value
      if isinstance(value, dict):
        return annotation.model_validate(value)
      raise ValidationError(
          f"Field '{field_name}' must be a {annotation.__name__} or dict"
      )

    if annotation is bool:
      if not isinstance(value, bool):
        raise ValidationError(
            f"Field '{field_name}' must be a bool, got {type(value).__name__}"
        )
      return value

    if annotation is int:
      if isinstance(value, bool) or not isinstance(value, int):
        raise ValidationError(
            f"Field '{field_name}' must be an int, got {type(value).__name__}"
        )
      if field_info is not None:
        if field_info.ge is not None and value < field_info.ge:
          raise ValidationError(
              f"Field '{field_name}' must be >= {field_info.ge}, got {value}"
          )
        if field_info.le is not None and value > field_info.le:
          raise ValidationError(
              f"Field '{field_name}' must be <= {field_info.le}, got {value}"
          )
      return value

    if annotation is str:
      if not isinstance(value, str):
        raise ValidationError(
            f"Field '{field_name}' must be a str, got {type(value).__name__}"
        )
      return value

    return value

  class BaseModel:  # type: ignore[no-redef]
    """僅於未安裝 Pydantic 時啟用的輕量 Pydantic v2 相容基底類別。"""

    model_config: dict[str, Any] = {}

    def __init__(self, **data: Any) -> None:
      cls = type(self)
      hints = get_type_hints(cls, globalns=globals(), localns=locals())
      field_names = [
          name for name in hints if name != "model_config" and not name.startswith("_")
      ]
      extra_policy = getattr(cls, "model_config", {}).get("extra", "ignore")
      if extra_policy == "forbid":
        unknown = set(data) - set(field_names)
        if unknown:
          raise ValidationError(f"Unexpected extra fields: {sorted(unknown)}")

      for name in field_names:
        annotation = hints[name]
        raw_default = getattr(cls, name, _UNSET)
        field_info = raw_default if isinstance(raw_default, _FieldInfo) else None

        if name in data:
          raw_value = data[name]
        elif field_info is not None:
          if field_info.default_factory is not None:
            raw_value = field_info.default_factory()
          elif field_info.default is not _UNSET:
            raw_value = field_info.default
          else:
            raise ValidationError(f"Missing required field '{name}'")
        elif raw_default is not _UNSET:
          raw_value = raw_default
        else:
          raise ValidationError(f"Missing required field '{name}'")

        coerced = _coerce_value(name, raw_value, annotation, field_info)
        object.__setattr__(self, name, coerced)

    @classmethod
    def model_validate(cls, obj: Any) -> Any:
      if isinstance(obj, cls):
        return obj
      if isinstance(obj, dict):
        return cls(**obj)
      raise ValidationError(
          f"{cls.__name__}.model_validate expects a dict, got {type(obj).__name__}"
      )

    @classmethod
    def model_validate_json(cls, json_data: Union[str, bytes]) -> Any:
      try:
        parsed = json.loads(json_data)
      except (json.JSONDecodeError, TypeError) as exc:
        raise ValidationError(f"Invalid JSON: {exc}") from exc
      return cls.model_validate(parsed)

    def _dump_value(self, value: Any, *, exclude_none: bool) -> Any:
      if isinstance(value, BaseModel):
        return value.model_dump(exclude_none=exclude_none)
      if isinstance(value, list):
        return [self._dump_value(item, exclude_none=exclude_none) for item in value]
      return value

    def model_dump(self, *, exclude_none: bool = False) -> dict[str, Any]:
      hints = get_type_hints(type(self), globalns=globals(), localns=locals())
      result: dict[str, Any] = {}
      for name in hints:
        if name == "model_config" or name.startswith("_"):
          continue
        value = getattr(self, name)
        if exclude_none and value is None:
          continue
        result[name] = self._dump_value(value, exclude_none=exclude_none)
      return result

    def model_dump_json(self, *, exclude_none: bool = False) -> str:
      return json.dumps(
          self.model_dump(exclude_none=exclude_none),
          separators=(",", ":"),
      )

    def __eq__(self, other: object) -> bool:
      if type(self) is not type(other):
        return NotImplemented
      return self.model_dump() == other.model_dump()  # type: ignore[attr-defined]

    def __repr__(self) -> str:
      fields_repr = ", ".join(
          f"{k}={v!r}" for k, v in self.model_dump().items()
      )
      return f"{type(self).__name__}({fields_repr})"


# ---------------------------------------------------------------------------
# 麻將牌張常數與純函式工具
# ---------------------------------------------------------------------------
WAN_TILES: frozenset[int] = frozenset(range(1, 10))
SUO_TILES: frozenset[int] = frozenset(range(11, 20))
TONG_TILES: frozenset[int] = frozenset(range(21, 30))
SUIT_TILES: frozenset[int] = WAN_TILES | SUO_TILES | TONG_TILES
WIND_TILES: frozenset[int] = frozenset(range(31, 35))
DRAGON_TILES: frozenset[int] = frozenset(range(41, 44))
HONOR_TILES: frozenset[int] = WIND_TILES | DRAGON_TILES
VALID_TILES: frozenset[int] = SUIT_TILES | HONOR_TILES


def is_valid_tile(tile: Any) -> bool:
  """檢查牌張編號是否為合法麻將牌（萬 1-9、條 11-19、筒 21-29、風 31-34、箭 41-43）。"""
  return (
      isinstance(tile, int)
      and not isinstance(tile, bool)
      and tile in VALID_TILES
  )


def is_suit_tile(tile: Any) -> bool:
  """檢查牌張編號是否為數牌（萬/條/筒）。"""
  return (
      isinstance(tile, int)
      and not isinstance(tile, bool)
      and tile in SUIT_TILES
  )


def is_honor_tile(tile: Any) -> bool:
  """檢查牌張編號是否為字牌（東南西北風與中白發）。"""
  return (
      isinstance(tile, int)
      and not isinstance(tile, bool)
      and tile in HONOR_TILES
  )


def is_terminal_tile(tile: Any) -> bool:
  """檢查牌張編號是否為么九數牌（1 或 9 萬/條/筒）。"""
  return is_suit_tile(tile) and (tile % 10 in (1, 9))


def is_valid_eat_meld(
    new_card: Any,
    meld_cards: Optional[Sequence[Any]],
    hand: Sequence[Any],
) -> bool:
  """驗證吃牌 (Chi) 組合是否與目標牌組成同花色順子且兩張搭子皆存在於手牌中。

  對應 `qkmjclient/checkscr.c:init_check_mode()` 的吃牌檢核邏輯（型態 7/8/9）。
  """
  if not is_suit_tile(new_card):
    return False
  if meld_cards is None or len(meld_cards) != 2:
    return False

  first, second = meld_cards[0], meld_cards[1]
  if not (is_suit_tile(first) and is_suit_tile(second)):
    return False
  if first == second:
    return False

  # 必須全部屬於同一花色（萬=0, 條=1, 筒=2）
  target_suit = new_card // 10
  if first // 10 != target_suit or second // 10 != target_suit:
    return False

  # 三張牌排序後必須嚴格連續形成順子
  low, mid, high = sorted((new_card, first, second))
  if not (low + 1 == mid and mid + 1 == high):
    return False

  # 吃牌所需的兩張不同手牌必須實際存在於目前手牌中
  return first in hand and second in hand


# ---------------------------------------------------------------------------
# 輸出與輸入網域模型
# ---------------------------------------------------------------------------
MahjongAction = Literal["discard", "eat", "pong", "kang", "win", "pass"]
MahjongPhase = Literal["discard", "claim"]


class MahjongDecision(BaseModel):
  """AI Agent 輸出決策模型（作為 ADK `output_schema`）。"""

  model_config = ConfigDict(extra="ignore")

  action: MahjongAction = Field(
      ...,
      description="Action to take: discard, eat, pong, kang, win, or pass.",
  )
  card: Optional[int] = Field(
      default=None,
      description="Target tile ID (1-9, 11-19, 21-29, 31-34, 41-43).",
  )
  meld_cards: Optional[list[int]] = Field(
      default=None,
      description="Hand tile IDs used to complete a meld (required for eat).",
  )

  def to_compact_json(self) -> str:
    """序列化為不含 `null` 欄位與多餘空白的精簡單行 JSON。"""
    payload = self.model_dump(exclude_none=True)
    return json.dumps(payload, separators=(",", ":"))


class GameContext(BaseModel):
  """對應 `ai_serialize_state()` 的 `context` 區塊（1-indexed 圈風與座位）。"""

  model_config = ConfigDict(extra="ignore")

  round_wind: int = Field(..., ge=1, le=4)
  dealer: int = Field(..., ge=1, le=4)
  my_seat: int = Field(..., ge=1, le=4)
  turn_seat: int = Field(..., ge=1, le=4)
  remain_cards: int = Field(..., ge=0)
  phase: MahjongPhase


class GameEvent(BaseModel):
  """對應 `ai_serialize_state()` 的 `event` 區塊。"""

  model_config = ConfigDict(extra="ignore")

  new_card: int
  from_seat: Optional[int] = Field(default=None, ge=1, le=4)


class PlayerMeld(BaseModel):
  """玩家已公開之單一副露紀錄（吃/碰/明槓/暗槓/加槓）。"""

  model_config = ConfigDict(extra="ignore")

  type: int
  card: int


class PlayerState(BaseModel):
  """單一座位的玩家狀態；自己附帶 `hand`，他家附帶 `hand_count`。"""

  model_config = ConfigDict(extra="ignore")

  seat: int = Field(..., ge=1, le=4)
  score: int = 0
  is_me: bool = False
  hand: Optional[list[int]] = None
  hand_count: Optional[int] = Field(default=None, ge=0)
  melds: list[PlayerMeld] = Field(default_factory=list)
  discards: list[int] = Field(default_factory=list)
  flowers: list[int] = Field(default_factory=list)


class LegalActions(BaseModel):
  """對應 `ai_serialize_state()` 的 `legal_actions` 合法動作旗標。"""

  model_config = ConfigDict(extra="ignore")

  can_discard: bool = False
  can_eat: bool = False
  can_pong: bool = False
  can_kang: bool = False
  can_win: bool = False


class GameState(BaseModel):
  """對應 `qkmjclient/ai_client.c:ai_serialize_state()` 的標準局勢輸入模型。"""

  model_config = ConfigDict(extra="ignore")

  cmd: str = "decision"
  context: GameContext
  event: GameEvent
  players: list[PlayerState] = Field(default_factory=list)
  legal_actions: LegalActions = Field(default_factory=LegalActions)

  def get_my_player(self) -> Optional[PlayerState]:
    """回傳目前 AI 自身座位的 `PlayerState`，找不到時回傳 `None`。"""
    for player in self.players:
      if player.is_me:
        return player
    for player in self.players:
      if player.seat == self.context.my_seat:
        return player
    return None

  def get_my_hand(self) -> list[int]:
    """回傳目前 AI 的暗牌列表複本（若未提供則回傳空列表）。"""
    me = self.get_my_player()
    if me is None or me.hand is None:
      return []
    return list(me.hand)

  def get_discardable_tiles(self) -> list[int]:
    """回傳在 `discard` 階段可合法打出的所有牌張（手牌加上剛摸進的 `new_card`）。"""
    tiles = self.get_my_hand()
    if self.context.phase == "discard" and is_valid_tile(self.event.new_card):
      tiles.append(self.event.new_card)
    return tiles
