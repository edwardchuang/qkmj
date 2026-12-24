# Testing Guide & Verification Pyramid

This document describes the complete testing pyramid for QKMJ—spanning C++ GoogleTest unit and MongoDB integration suites, live Python end-to-end (E2E) integration tests, Python Google ADK agent tests and evaluations, and standalone CLI debugging tools.

---

## Testing Pyramid Overview

| Layer | Runner / Command | External Dependencies | Targets / Modules |
| :--- | :--- | :--- | :--- |
| **C++ Unit Tests** | `ctest --test-dir build -L unit --output-on-failure` | None (fully offline) | `AIClientTest` (`test_ai`), `LoggingTest` (`test_logging`), `ProtocolTest` (`test_protocol`), `MahjongRulesTest` (`test_mahjong_rules`) |
| **C++ Integration Test** | `ctest --test-dir build -L integration --output-on-failure` | MongoDB (`MONGO_URI`) | `SessionManagerTest` (`session_test`) |
| **Python E2E Integration** | `python3 -m unittest discover -s tests/integration -v` | Compiled binaries (`ai_debug`, `mjgps`) + MongoDB (for `mjgps`) | `tests/integration/test_ai_http_e2e.py`, `tests/integration/test_mjgps_e2e.py` |
| **Python ADK Agent Unit** | `pytest agent/tests -v` | None (fully offline) | `agent/tests/test_core.py`, `agent/tests/test_deploy.py` |
| **Python ADK Evals** | `adk eval agent agent/sample/*.evalset.json --config_file_path=agent/eval_config.json --print_detailed_results` | Vertex AI credentials | `agent/sample/*.evalset.json` |
| **CLI Tools & Manual Test** | `./build/kifu`, `./build/ai_debug`, `./build/sensei`, `./build/conn_test` | MongoDB (`kifu`) or AI endpoint (`ai_debug`, `sensei`, `conn_test`) | `tools/kifu_tool.c`, `tools/ai_debug_tool.c`, `tools/ai_interactive_client.c`, `tests/connection_test.c` |

---

## Building the Test Targets

Testing is enabled by default (`-DBUILD_TESTING=ON`). CMake fetches GoogleTest v1.17.0 via `FetchContent` and builds all C++ test binaries and CLI tools:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

---

## 1. C++ Unit Tests (`ctest -L unit`)

All suites labeled `unit` run completely offline with zero external network or database dependencies.

```bash
ctest --test-dir build -L unit --output-on-failure
```

### 1.1 `AIClientTest` (`test_ai`)
*   **Source:** `tests/test_ai_client.cpp` (links `qkmjclient/ai_client.c`, `tests/mock_qkmj.c`, `qkmj_common`)
*   **Coverage:**
    *   State serialization (`ai_serialize_state()`): discard & claim phases, 1-indexed `round_wind` (`EAST=1`), populated per-seat `discards` history, and phase-specific `legal_actions`.
    *   Request wrapping (`ai_serialize_request()`): local ADK (`appName: "agent"`) and Vertex AI Reasoning Engine (`class_method: "query"`, `input.message`, with and without `input.session_id`).
    *   Decision parsing (`ai_parse_decision()`): direct JSON, Markdown fences, wrapped arrays, SSE multi-event streams, Gemini `include_thoughts=True` multi-part responses (skipping `"thought": true`), thought-only safety (`AI_ACTION_NONE`), and invalid input handling.
*   **Run directly:** `./build/test_ai` or `ctest --test-dir build -R AIClientTest -V`

### 1.2 `LoggingTest` (`test_logging`)
*   **Source:** `tests/test_logging.cpp` (compiles `qkmjclient/misc.c` with `-DLOGGING_TEST`, `qkmjclient/ai_client.c`, `tests/mock_qkmj.c`, and a mock `send_json()`)
*   **Coverage:**
    *   `send_game_log()` (`901` `MSG_LOG_TRACE`): `match_id`, `action`, `card`, embedded `state` with 1-indexed `round_wind`/`dealer`, and optional `extra`.
    *   `write_check(0)` Pass logging: records available `can_eat`/`can_pong`/`can_kang`/`can_win` flags in `extra`.
    *   `broadcast_game_result()` (`900` `MSG_GAME_RECORD`): win and sea-bottom draw payloads (`winner` + backward-compat `winer`, `card_owner`, `is_draw`, `tais`, `moneys`, `match_id`), plus safe skip when `current_match_id` is empty.
    *   `MatchIdFormat`: verifies the 12-character uppercase hex byte-reversed timestamp format.
*   **Run directly:** `./build/test_logging` or `ctest --test-dir build -R LoggingTest -V`

### 1.3 `ProtocolTest` (`test_protocol`)
*   **Source:** `tests/test_protocol.cpp` (links `qkmj_common` / `common/protocol.c` over POSIX `socketpair`)
*   **Coverage:**
    *   UTF-8 nested object/array round-trip (`RoundTripWithPayload`) and `NULL` payload round-trip (`RoundTripNullPayload`).
    *   Pipelined multi-frame framing (`PipelinedMultipleFrames`) verifying `MSG_PEEK` boundary separation.
    *   50 KB non-blocking (`O_NONBLOCK`) transfer under small kernel buffers (`LargeNonBlockingPayload`).
    *   Oversized packet rejection at `>= 65536` bytes (`RejectsOversizedPacket`) with ownership cleanup.
    *   Defensive checks for invalid `fd` / `NULL` output pointers (`InvalidFdAndNullOutputArgs`), malformed JSON / missing `id` (`MalformedJsonAndMissingId`), peer EOF / truncated frames (`PeerClosedEof`), and delayed fragmented writes (`BoundaryFragmentedWrite`).
*   **Run directly:** `./build/test_protocol` or `ctest --test-dir build -R ProtocolTest -V`

### 1.4 `MahjongRulesTest` (`test_mahjong_rules`)
*   **Source:** `tests/test_mahjong_rules.cpp` (links `qkmjclient/check.c`, `qkmjclient/chkmake.c`, `tests/mock_qkmj.c`, `qkmj_common`)
*   **Coverage (38 test cases):**
    *   Claim & flower logic (`check.c`): `search_card`, `check_eat` (next-player-only, low/mid/high, terminals, cross-suit/honor rejection), `check_pong`, `check_kang` (concealed & add-to-pong), `check_card`, `check_flower`, `check_begin_flower`.
    *   Claim adjudication (`compare_check`): `Win > Kang > Pong > Eat` priority, multi-winner Ron turn order, Kang variants (`3` / `11` / `12`), and remote broadcasts over `socketpair`.
    *   Hand decomposition & Taiwan 16-tile scoring (`chkmake.c`): valid/invalid winning hands, multi-decomposition selection, and all `check_tai` scoring patterns (Dealer, Menqing, Self-Draw, Winds, Dragons, Flowers & Flower Sets, PingHu, Outside Hands, Concealed Triplets, Kangs, Flushes, Three Dragons, Four Winds, All Honors, Heaven/Earth/Human Win, Consecutive Dealer).
*   **Run directly:** `./build/test_mahjong_rules` or `ctest --test-dir build -R MahjongRulesTest -V`

---

## 2. C++ MongoDB Integration Test (`ctest -L integration`)

### `SessionManagerTest` (`session_test`)
*   **Source:** `tests/test_session_manager.cpp` (links `qkmjserver/session_manager.c`, `qkmjserver/mongo.c`, `qkmjserver/logger.c`, `qkmjserver/mjgps_mongo_helpers.c`)
*   **Prerequisites:** A reachable MongoDB instance via `MONGO_URI` (default: `mongodb://localhost:27017`). Drops `qkmj.active_sessions` before and after each test case.
*   **Test Cases:** `CreateAndCheckOnline`, `DestroySession`, `UpdateStatus`, `Heartbeat`, `DuplicateSessionUpsert`, `DestroyByServer`.
*   **Execution:**
    ```bash
    MONGO_URI="mongodb://localhost:27017" ctest --test-dir build -L integration --output-on-failure
    # Or directly:
    MONGO_URI="mongodb://localhost:27017" ./build/session_test
    ```

---

## 3. Python E2E Integration Tests (`tests/integration/`)

End-to-end integration tests exercise the real compiled C binaries over live TCP sockets and live `libcurl` HTTP connections.

```bash
# Run all Python E2E integration tests (set QKMJ_BUILD_DIR if not ./build)
QKMJ_BUILD_DIR=build python3 -m unittest discover -s tests/integration -v

# Strict mode (used in CI): fail instead of skipping if binaries or MongoDB are unavailable
QKMJ_BUILD_DIR=build REQUIRE_INTEGRATION_TESTS=1 python3 -m unittest discover -s tests/integration -v
```

### 3.1 `tests/integration/test_mjgps_e2e.py`
*   Launches a live `mjgps` process on an ephemeral TCP port backed by MongoDB (`MONGO_URI`) and connects with a stdlib-only NUL-terminated JSON client (`QkmjProtocolClient`).
*   **Test Cases (5):**
    *   `test_auth_bypass_rejected`: verifies pre-auth rejection of authenticated commands before `login == 2`.
    *   `test_register_login_and_password_verification`: verifies account registration (`103`), SHA-512 password login (`102`), and wrong-password rejection (`4`).
    *   `test_duplicate_login_and_kill_duplicate`: verifies duplicate-login detection (`6`) and `105` (`MSG_KILL_DUPLICATE`).
    *   `test_table_lifecycle_and_match_id`: verifies table check/open/join/game-start (`14`, `12`, `11`, `15`) and 12-hex `match_id` generation.
    *   `test_invalid_username_rejected`: verifies malformed/empty/whitespace usernames are rejected cleanly.

### 3.2 `tests/integration/test_ai_http_e2e.py`
*   Starts an in-process `ThreadingHTTPServer` mock and invokes the real compiled `ai_debug` binary (`libcurl` + `qkmjclient/ai_client.c`).
*   **Test Cases (3):**
    *   `test_local_adk_http_roundtrip`: verifies real HTTP session registration (`/apps/agent/...`) and `/run` decision parsing.
    *   `test_reasoning_engine_http_roundtrip`: verifies Vertex AI Agent Engine `:query` session creation (`async_create_session`), `input.session_id` propagation, and Gemini `include_thoughts=True` multi-part response parsing.
    *   `test_http_error_graceful_fallback`: verifies graceful failure handling and fallback to manual mode on HTTP errors.

---

## 4. Python ADK Agent Unit & Eval Tests (`agent/`)

See [agent/README.md](../agent/README.md) for virtual environment setup (`pip install -r agent/requirements.txt pytest`).

### 4.1 Offline Unit Tests (`agent/tests/`)
Zero GCP credentials or network access required:

```bash
pytest agent/tests -v
# Or with built-in unittest:
python3 -m unittest discover -s agent/tests -v
```

*   `agent/tests/test_core.py`: Tests `AgentConfig` & `resolve_git_hash()`, Pydantic v2 `schemas.py` & tile/eat helpers, `prompts.py`, `callbacks.py` legality validation and deterministic repair, `agent/sample/*.evalset.json` regression checks, and `LlmAgent`/`App` construction.
*   `agent/tests/test_deploy.py`: Tests `requirements.txt` & `eval_config.json` checks, old Agent Engine cleanup, idempotent update vs create dispatch, `--dry-run` mode, and `GlobalAdkApp` global routing.

### 4.2 ADK Evaluation Suite (`adk eval`)
Requires Vertex AI credentials (`GOOGLE_GENAI_USE_VERTEXAI=TRUE`, `GOOGLE_CLOUD_PROJECT`, `GOOGLE_CLOUD_LOCATION=global`):

```bash
adk eval agent agent/sample/*.evalset.json \
  --config_file_path=agent/eval_config.json \
  --print_detailed_results
```

---

## 5. Standalone CLI Tools (`tools/`) & Manual `conn_test`

Built when `-DBUILD_TOOLS=ON` (default) and `-DBUILD_TESTING=ON`:

| Binary | Source File | Purpose & Usage |
| :--- | :--- | :--- |
| `kifu` | `tools/kifu_tool.c` | Interactive MongoDB match browser (`MONGO_URI`). Commands: `list`, `show <match_id>`, `dump <match_id> [move_serial]`, `debug <on\|off>`. |
| `ai_debug` | `tools/ai_debug_tool.c` | Single-shot live AI debugger using `qkmjclient/ai_client.c` and `tests/mock_qkmj.c`. Usage: `./build/ai_debug [card\|claim]`. |
| `sensei` | `tools/ai_interactive_client.c` | Interactive AI shell supporting `kifu dump` JSON paste, `hand`, `name`, `flag`, `session`, `run [phase card from]`, `debug <0\|1>`, `status`. |
| `conn_test` | `tests/connection_test.c` | Manual standalone smoke test (linked with `tests/mock_qkmj.c` and `qkmjclient/ai_client.c`) exercising `ai_init()`, `ai_set_enabled(1)`, and `ai_get_decision()`. Usage: `AI_ENDPOINT=http://localhost:8000 ./build/conn_test`. |
