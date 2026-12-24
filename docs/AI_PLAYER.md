# AI Player Integration

This document describes the AI gameplay integration between the C client (`qkmjclient/ai_client.c`) and the modernized **Google ADK** Mahjong agent (`agent/`). When AI mode is enabled, the client serializes the full Taiwan 16-tile Mahjong game state and legal actions to JSON, sends an HTTP POST via `libcurl` to a local ADK server or Vertex AI Agent Engine, parses the returned decision, and executes it in the game loop.

For ADK agent internals, evaluation (`adk eval`), and Vertex AI deployment instructions, see [agent/README.md](../agent/README.md).

---

## 1. Architecture Overview

```mermaid
graph LR
    A["QKMJ Client (qkmjclient/ai_client.c)"] -- "1. HTTP POST GameState JSON" --> B["ADK API Server / Vertex AI Agent Engine"]
    B -- "2. before_model_callback (capture state)" --> C["Gemini 3 LlmAgent (BuiltInPlanner + output_schema)"]
    C -- "3. after_model_callback (legality verify & repair)" --> B
    B -- "4. Compact Decision JSON" --> A
    A -- "5. Execute Move & Log Trace (901)" --> D["Table Host / GPS Server"]
```

*   **Transport:** HTTP/HTTPS POST via `libcurl` (`60s` timeout per attempt, up to `3` attempts, automatic HTTP `401` token refresh for Agent Engine).
*   **TLS Verification:** Enabled by default (`CURLOPT_SSL_VERIFYPEER=1`, `CURLOPT_SSL_VERIFYHOST=2`). Set `AI_INSECURE_TLS=1` only for local self-signed development endpoints.
*   **Safety Fallback:** If session registration fails, the HTTP call exhausts retries, or the response cannot be parsed into a legal action/card in hand, the client automatically calls `ai_set_enabled(0)` and hands control back to manual mode.

---

## 2. Configuration (Environment Variables)

| Variable | Default | Description |
| :--- | :--- | :--- |
| `AI_MODE` | *(disabled)* | Set to `auto` (`AI_MODE=auto`) to auto-enable AI mode via `ai_maybe_auto_enable()` once GPS login (`MSG_WELCOME`) and UI setup finish |
| `AI_ENDPOINT` | `http://localhost:8000` | Base URL for local ADK API server, OR an explicit Vertex AI Reasoning Engine URL (`:query` / `:streamQuery`) |
| `AI_AGENTENGINE_REGION` | *(unset)* | GCP region (e.g., `asia-east1`). When set with Project ID and Resource ID, activates Reasoning Engine mode |
| `AI_AGENTENGINE_PROJECTID` | *(unset)* | GCP Project ID for Vertex AI Agent Engine |
| `AI_AGENTENGINE_RESOURCEID` | *(unset)* | Vertex AI Reasoning Engine / Agent Engine resource ID |
| `AI_TOKEN` | *(unset)* | Static OAuth2 Bearer token fallback for Agent Engine (when running on GCP, tokens are automatically fetched/refreshed from the Metadata Server) |
| `AI_DEBUG` | `0` | Enable verbose AI request/response debug logs (`1` or `true`, case-insensitive) |
| `AI_DEBUG_LOG` | `stderr` | File path to append AI debug/error logs (recommended during interactive play so logs do not corrupt the `ncursesw` TUI) |
| `AI_INSECURE_TLS` | `0` | Set to `1` to disable TLS certificate/hostname checks (local dev only) |

### Endpoint Selection & Session Propagation

1.  **Local ADK API Server (default `http://localhost:8000`):**
    *   **Session Registration:** `POST {AI_ENDPOINT}/apps/agent/users/{url_encoded_name}/sessions/{uuid_v4}` with body `{}`. (HTTP `404` is tolerated as a local fallback.)
    *   **Decision Request:** `POST {AI_ENDPOINT}/run` wrapping the serialized state string inside:
        ```json
        {
          "appName": "agent",
          "userId": "Alice",
          "sessionId": "<uuid-v4>",
          "newMessage": { "role": "user", "parts": [{ "text": "<inner_state_json>" }] }
        }
        ```
2.  **Vertex AI Agent Engine (Reasoning Engine Mode):**
    *   Activated when all three `AI_AGENTENGINE_*` variables are set (constructing `https://<region>-aiplatform.googleapis.com/v1/projects/<project>/locations/<region>/reasoningEngines/<resource_id>:query`) **or** when `AI_ENDPOINT` contains `:query` or `:streamQuery`.
    *   **Session Registration:** Always calls the `:query` URL (rewriting `:streamQuery` and stripping query strings such as `?alt=sse`) with `{"class_method": "async_create_session", "input": {"user_id": "Alice"}}`. Extracts the returned session identifier from `"output"` (string or object keys `session_id` / `session` / `id`) into `ai_gcp_session_name`.
    *   **Decision Request:** Posts to `AI_ENDPOINT` with `class_method: "query"` (or `"stream_query"` when `:streamQuery` is in the URL), propagating `input.session_id` (when registered) and `input.message` as the raw state JSON string:
        ```json
        {
          "class_method": "query",
          "input": {
            "user_id": "Alice",
            "session_id": "<agent_engine_session_id>",
            "message": "<inner_state_json>"
          }
        }
        ```

---

## 3. Game Phases

### Phase A: Discard Phase (`"discard"`)
*   **Context:** Taiwan 16-tile Mahjong. The player holds up to 16 concealed tiles in `hand` (fewer after exposed melds) plus the newly drawn tile in `event.new_card` (17 active tiles before discarding). Must discard one tile, or declare self-draw Win (`win`) / concealed or add-Kong (`kang`) when eligible.
*   **Trigger:** Self-draw check in `qkmjclient/checkscr.c:init_check_mode()` (`card_owner == my_sit`) and discard loop in `qkmjclient/qkmj.c:run_ai_turn_hooks()` (`play_mode == THROW_CARD`).

### Phase B: Claim Phase (`"claim"`)
*   **Context:** Another player (`event.from_seat`) discarded `event.new_card`. The AI may interrupt to Eat (`eat`), Pong (`pong`), Ming-Kang (`kang`), Win (`win`), or Pass (`pass`).
*   **Trigger:** `qkmjclient/checkscr.c:init_check_mode()` when `card_owner != my_sit`.

---

## 4. Data Protocol (JSON Schema)

### Request Payload (`ai_serialize_state()` in `qkmjclient/ai_client.c`)

Tile IDs: `1`–`9` (Wan / 萬), `11`–`19` (Suo / 索), `21`–`29` (Tong / 筒), `31`–`34` (Winds: East, South, West, North), `41`–`43` (Dragons: Red, White, Green), `51`–`58` (Flowers, mapped to `0`–`7` in `flowers`).

```json
{
  "cmd": "decision",
  "user_id": "Alice",
  "session_id": "550e8400-e29b-41d4-a716-446655440000",
  "context": {
    "round_wind": 1,
    "dealer": 1,
    "my_seat": 1,
    "turn_seat": 1,
    "remain_cards": 88,
    "phase": "discard"
  },
  "event": {
    "new_card": 23,
    "from_seat": 2
  },
  "players": [
    {
      "seat": 1,
      "score": 40000,
      "is_me": true,
      "hand": [1, 2, 3, 5, 6, 7, 11, 12, 13, 22, 22, 24, 25, 31, 31, 41],
      "melds": [
        { "type": 2, "card": 33 }
      ],
      "discards": [34, 42, 9],
      "flowers": [0, 1]
    },
    {
      "seat": 2,
      "score": 40000,
      "is_me": false,
      "hand_count": 16,
      "melds": [],
      "discards": [19, 43],
      "flowers": []
    }
  ],
  "legal_actions": {
    "can_discard": true,
    "can_win": false,
    "can_kang": false
  }
}
```

Field notes:
*   `context.round_wind`: **1-indexed** (`1`: East, `2`: South, `3`: West, `4`: North), matching `EAST=1..NORTH=4` in `qkmjclient/mjdef.h` and `GameContext` (`ge=1, le=4`) in `agent/schemas.py`.
*   `event.from_seat`: Present only during `"claim"` phase.
*   `players[i].hand` / `hand_count`: `hand` is populated for `"is_me": true` (16 concealed tiles at round start in Taiwan 16-tile Mahjong); `hand_count` (`16` initially, reduced by 3 per meld) is populated for opponents (`"is_me": false`).
*   `players[i].discards`: Populated per-seat discard history recorded via `record_discard()` (up to `POOL_MAX_DISCARDS = 32`).
*   `players[i].melds`: Exposed melds (`type`: `1`=Chi, `2`=Pong, `3`=Ming-Kang, `11`=An-Kang, `12`=Jia-Kang; `card`: representative tile ID).
*   `legal_actions`: `"discard"` phase populates `can_discard`, `can_win`, `can_kang`; `"claim"` phase populates `can_eat`, `can_pong`, `can_kang`, `can_win`.

### Response Payload & Multi-Part Parsing (`ai_parse_decision()`)

The agent returns a compact JSON decision object (conforming to `MahjongDecision` in `agent/schemas.py`):

```json
{
  "action": "eat",
  "card": 23,
  "meld_cards": [21, 22]
}
```

*   `action`: `"discard"`, `"eat"`, `"pong"`, `"kang"`, `"win"`, or `"pass"`.
*   `card`: Tile ID to discard (required for `"discard"`) or claimed tile ID (optional/normalized for `"eat"`, `"pong"`, `"kang"`). Omitted for `"win"` and `"pass"`.
*   `meld_cards`: Required for `"eat"` — the exact two tile IDs from the player's concealed `hand` that form a same-suit sequence with `event.new_card`.

`ai_parse_decision()` in `qkmjclient/ai_client.c` natively handles:
*   Direct JSON objects and Markdown-fenced ```` ```json ... ``` ```` blocks.
*   ADK/Gemini wrapped objects & arrays (`{"content": {"parts": [...]}}`), `GenerateContentResponse` (`{"candidates": [...]}`), Reasoning Engine `{"output": ...}`, and multi-event SSE streams (`data: ...`).
*   **Gemini `include_thoughts=True` multi-part responses:** Iterates `content.parts[]` and explicitly skips every part marked `"thought": true` so intermediate reasoning text (even if it mentions candidate JSON) is never parsed as the final decision. A response containing only thought parts returns `AI_ACTION_NONE`.

---

## 5. ADK Agent Guardrails (`agent/`)

To guarantee wire-compatible, physically legal moves from Gemini 3 (`agent/agent.py`, `agent/schemas.py`, `agent/callbacks.py`):

*   **Structured Output Schema:** `LlmAgent` enforces Pydantic v2 `output_schema=MahjongDecision` with low temperature (`QK_AGENT_TEMPERATURE=0.1`) and `BuiltInPlanner(ThinkingConfig(thinking_level="MINIMAL", include_thoughts=True))`.
*   **`before_model_callback` (`capture_game_state_callback`):** Parses incoming `GameState` JSON into `callback_context.state["current_game_state"]`.
*   **`after_model_callback` (`validate_and_repair_decision_callback`):**
    *   Preserves `thought=True` reasoning parts untouched.
    *   Validates phase legality, tile ownership (discard must be in hand or `new_card`), and `eat` sequence validity (`is_valid_eat_meld()`).
    *   Deterministically repairs hallucinated or illegal moves (`choose_heuristic_discard()` in `"discard"` phase; `"pass"` in `"claim"` phase) and serializes compact single-line JSON with `exclude_none=True`.
*   **Context Compaction:** Wraps `root_agent` in an ADK `App` with `EventsCompactionConfig` (`QK_COMPACTION_INTERVAL=6`, `QK_COMPACTION_OVERLAP=2`) to keep multi-turn latency bounded.

---

## 6. Client Commands & UI Indicators

*   `/AI`: Show current AI mode status.
*   `/AI ON`: Register a new AI session and enable AI autopilot. Broadcasts `130` (`MSG_AI_MODE`, `{"sit": my_sit, "enabled": 1}`) to the table.
*   `/AI OFF`: Disable AI autopilot and broadcast `{"sit": my_sit, "enabled": 0}`.
*   **UI Indicators:** Local status bar displays an inverted `AI` badge and comments `"開啟 AI 模式"` / `"關閉 AI 模式"`; remote peers render `(AI)` beside the player's name on the scoreboard.

---

## 7. MongoDB Telemetry & Logging (`qkmj.logs`)

All gameplay and AI traces are persisted to the MongoDB `qkmj.logs` collection via `mjgps`:

| MongoDB `level` | Protocol ID | Producer | Contents |
| :--- | :--- | :--- | :--- |
| `"ai_trace"` | `901` (`MSG_LOG_TRACE`) | `qkmjclient/ai_client.c` | AI `registration` and `decision` events with `session_id`, `user_id`, expanded `request` JSON, `response`, and optional `error` |
| `"game_trace"` | `901` (`MSG_LOG_TRACE`) | `qkmjclient/misc.c` | Per-move actions (`Draw`, `Throw`, `Eat`, `Pong`, `Kang`, `Win`, `Ting`, `Pass`, `DEADLOCK_DIAG`, `CLIENT_STALL_DIAG`) with `match_id`, `move_serial`, `is_ai`, `ai_session_id`, full serialized `state`, and optional `extra` |
| `"game_record"` | `900` (`MSG_GAME_RECORD`) | `qkmjclient/misc.c` -> `qkmjserver/logger.c` | End-of-round settlement (`winner`/`winer`, `card_owner`, `is_draw`, `cards`, `tais`, `moneys`, `match_id`) wrapped with top-level `level: "game_record"`, `timestamp`, and `match_id` |
