# QKMJ Refactoring Project

This is a modernized version of the **QKMJ** (Taiwan 16-tile Mahjong) system, originally created by sywu (吳先祐) and forked from 0.94 beta. The codebase has been refactored for modern C17/C++17 standards, UTF-8 internationalization, network/authentication security, modular maintainability, and AI gameplay integration via Google ADK.

## Modernization Highlights

*   **Modern C17 / C++17 & Zero-`goto` Modularization:** Refactored core client (`qkmjclient/`) and server (`qkmjserver/`) modules to C17/C++17 with `-Wall -Wextra`, eliminating all `goto` statements and decomposing monolithic handlers into focused, testable functions.
*   **Shared NUL-Terminated JSON Protocol (`common/`):** Replaced legacy 3-digit string/binary framing with a unified NUL-terminated JSON packet layer (`{"id": <int>, "data": {...}}\0`, max 65536 bytes) built on POSIX `poll()` with send/receive deadlines.
*   **UTF-8 & `ncursesw` TUI:** Migrated from Big-5 to UTF-8 encoding with `ncursesw` wide-character rendering, ncurses color pairs, and UTF-8 column-width-aware cursor editing.
*   **Security & Robustness:**
    *   SHA-512 `crypt()` (`$6$` with 16-character `/dev/urandom` salt) password hashing with constant-time comparison and backward compatibility for legacy DES hashes.
    *   Strict pre-authentication vs authenticated (`login == 2`) command enforcement on `mjgps`.
    *   POSIX `poll()` server event loop in `mjgps` (eliminating `select()` / `FD_SETSIZE` limits).
    *   Bounds-checked string/memory operations (`strncpy`, `snprintf`, `memmove`) and TLS verification enabled by default for AI HTTP calls.
*   **MongoDB Persistence & Session Tracking:** Stateless user repository (`user_repo.c/.h`), MongoDB-backed active session tracking (`session_manager.c/.h`), and structured JSON/BSON logging (`game_record`, `game_trace`, `ai_trace`).
*   **Modernized AI Agent (`agent/`):** Taiwan 16-tile Mahjong AI built with **Google ADK** (`LlmAgent`, Gemini 3 `BuiltInPlanner`, Pydantic v2 `output_schema`, legality-repair callbacks, and `EventsCompactionConfig`), supporting both local ADK API servers and Vertex AI Agent Engine.

## Repository Layout

```text
.
├── common/         # Shared NUL-terminated JSON protocol layer (protocol.c, protocol_def.h)
├── qkmjclient/     # ncursesw Mahjong client (qkmj) and libcurl AI client (ai_client.c)
├── qkmjserver/     # GPS lobby server (mjgps), user utility (mjrec), MongoDB & session layers
├── tools/          # Standalone CLI tools (kifu, ai_debug, sensei)
├── agent/          # Google ADK Python AI agent (QK_Agent) and Vertex AI deployment
├── tests/          # GoogleTest C++ suites, manual conn_test, and Python E2E integration tests
├── web/            # Custom ttyd HTML template for containerized browser play
├── terraform/      # GCP Infrastructure-as-Code (GCE server, Artifact Registry, Cloud Run client)
└── docs/           # Architecture, protocol, AI, containerization, and testing documentation
```

## Build Instructions

### Prerequisites

*   **CMake** (>= 3.14)
*   **C / C++ Compiler** with C17 and C++17 support (GCC or Clang)
*   `pkg-config`
*   `ncursesw` (wide-character curses development library, e.g., `libncursesw5-dev` / `ncurses-dev`)
*   `libcjson` (`libcjson-dev` / `cjson-dev`)
*   `libcurl` (`libcurl4-openssl-dev` / `curl-dev`)
*   `libmongoc-1.0` & `libbson-1.0` (`libmongoc-dev`, `libbson-dev`)
*   `libcrypt` (required by `mjgps` for SHA-512 `crypt()` password hashing)
*   **Python 3.12+** (optional, for the `agent/` ADK AI player and Python E2E integration tests)

### CMake Options

| Option | Default | Description |
| :--- | :--- | :--- |
| `BUILD_CLIENT` | `ON` | Build the `ncursesw` client (`qkmj`) |
| `BUILD_SERVER` | `ON` | Build the GPS server and account utility (`mjgps`, `mjrec`) |
| `BUILD_TOOLS` | `ON` | Build standalone CLI tools (`kifu`, `ai_debug`, `sensei`) |
| `BUILD_TESTING` | `ON` | Fetch GoogleTest and build unit, integration, and connection tests |
| `GENERATE_AGENT_VERSION` | `OFF` | Write `agent/version.py` into the source tree during configure (by default writes `${CMAKE_BINARY_DIR}/agent_version.py`) |

### Compiling

```bash
# Configure and build (defaults to Release when CMAKE_BUILD_TYPE is unset)
cmake -S . -B build
cmake --build build

# Explicit Release build (optimized, no debug pause)
cmake -S . -B build_release -DCMAKE_BUILD_TYPE=Release
cmake --build build_release

# Example: build only the client (e.g., without MongoDB headers)
cmake -S . -B build_client -DBUILD_SERVER=OFF -DBUILD_TOOLS=OFF -DBUILD_TESTING=OFF
cmake --build build_client --target qkmj
```

Building with default options produces the following executables in `build/`:

*   `qkmj`: The `ncursesw` Mahjong client application.
*   `mjgps`: The GPS lobby, matchmaking, and account server.
*   `mjrec`: The MongoDB user account management utility.
*   `kifu`: The MongoDB match record and move-history browser (`tools/kifu_tool.c`).
*   `ai_debug`: Single-shot AI decision debugger (`tools/ai_debug_tool.c`).
*   `sensei`: Interactive AI testing shell (`tools/ai_interactive_client.c`).

## Running Tests

See [docs/UNIT_TESTS.md](docs/UNIT_TESTS.md) for the complete test matrix and suite details.

```bash
# 1. C++ unit tests (no external services required)
ctest --test-dir build -L unit --output-on-failure

# 2. C++ MongoDB integration tests (requires running MongoDB / MONGO_URI)
ctest --test-dir build -L integration --output-on-failure

# 3. Python E2E integration tests (live mjgps TCP & live ai_debug libcurl HTTP)
python3 -m unittest discover -s tests/integration -v

# 4. Python ADK Agent offline unit tests
pytest agent/tests -v
```

## Usage

### Running the Server (`mjgps`)

```bash
./build/mjgps [port]
```

Listens on `0.0.0.0` with default port `7001` (`DEFAULT_GPS_IP` / `DEFAULT_GPS_PORT` in `qkmjserver/mjgps.h`).

### Running the Client (`qkmj`)

```bash
./build/qkmj [server_ip] [port]
```

Connects to default server `127.0.0.1` and default port `7001` (`DEFAULT_GPS_IP` / `DEFAULT_GPS_PORT` in `qkmjclient/mjdef.h`).

### Running Account Utility (`mjrec`)

```bash
MONGO_URI="mongodb://localhost:27017" ./build/mjrec
```

Connects interactively to MongoDB (`users` collection) to query, modify, or delete player accounts.

### Running Standalone CLI Tools (`kifu`, `ai_debug`, `sensei`)

```bash
# Browse and replay MongoDB match records (commands: list, show <match_id>, dump <match_id> [move_serial], debug <on|off>)
./build/kifu

# Single-shot AI decision test (discard or claim phase)
AI_ENDPOINT="http://localhost:8000" ./build/ai_debug [card|claim]

# Interactive AI shell (paste `kifu dump` JSON states or set hands/flags manually)
AI_ENDPOINT="http://localhost:8000" ./build/sensei
```

## Environment Variables

### Server (`mjgps`)

| Variable | Default | Description |
| :--- | :--- | :--- |
| `PORT` | `7001` | Server listening port (overrides CLI `[port]` argument) |
| `MONGO_URI` | `mongodb://localhost:27017` | MongoDB connection string |
| `LOGIN_LIMIT` | `200` | Maximum concurrent logged-in users (capped at `MAX_PLAYER - 1 = 499`) |
| `SSL_CERT_FILE` | Auto-detected | Custom CA certificate bundle path for TLS-enabled MongoDB URIs |
| `MONGO_LOG_LEVEL` | `INFO` | Minimum log severity persisted to MongoDB (`DEBUG`, `INFO`, `WARN`, `ERROR`, `FATAL`) |

### Client (`qkmj`) & AI CLI Tools (`ai_debug`, `sensei`)

| Variable | Default | Description |
| :--- | :--- | :--- |
| `QKMJRC_PATH` | `$HOME/.qkmjrc` | Custom path to the client configuration file |
| `HOME` | — | Used to locate default `~/.qkmjrc` when `QKMJRC_PATH` is unset |
| `AI_MODE` | Disabled | Set to `auto` (`AI_MODE=auto`) to enable AI gameplay automatically after login |
| `AI_ENDPOINT` | `http://localhost:8000` | AI backend URL (local ADK server or Vertex AI `:query` / `:streamQuery` URL) |
| `AI_AGENTENGINE_REGION` | — | GCP region for Vertex AI Agent Engine (e.g., `asia-east1`) |
| `AI_AGENTENGINE_PROJECTID` | — | GCP Project ID for Vertex AI Agent Engine |
| `AI_AGENTENGINE_RESOURCEID` | — | Vertex AI Reasoning Engine / Agent Engine resource ID |
| `AI_TOKEN` | — | Static OAuth2 Bearer token fallback for Agent Engine (Metadata Server used automatically on GCP) |
| `AI_DEBUG` | `0` | Enable verbose AI diagnostics (`1` or `true`) |
| `AI_DEBUG_LOG` | `stderr` | File path to append AI debug/error logs (prevents output from corrupting the `ncursesw` TUI) |
| `AI_INSECURE_TLS` | `0` | Set to `1` to disable TLS certificate/host verification (for self-signed local dev endpoints only) |

### Utilities (`mjrec`, `kifu`)

| Variable | Default | Description |
| :--- | :--- | :--- |
| `MONGO_URI` | `mongodb://localhost:27017` | MongoDB connection string |

## Documentation

*   [docs/COMMANDS.md](docs/COMMANDS.md): Bilingual (English / Traditional Chinese) client-server & P2P protocol specification and command reference.
*   [docs/PROTOCOL_MAPPING.md](docs/PROTOCOL_MAPPING.md): Exact JSON payload schemas for every protocol command ID.
*   [docs/AI_PLAYER.md](docs/AI_PLAYER.md): AI gameplay architecture, JSON decision protocol, ADK guardrails, and logging.
*   [docs/UNIT_TESTS.md](docs/UNIT_TESTS.md): Complete C++, Python E2E, ADK Agent, and CLI tool testing guide.
*   [docs/CLIENT_CONTAINERIZATION.md](docs/CLIENT_CONTAINERIZATION.md): Multi-stage `Dockerfile.client`, `ttyd` web client, Artifact Registry, and Cloud Run / Terraform deployment.
*   [docs/REFACTOR_PLAN_MONGO.md](docs/REFACTOR_PLAN_MONGO.md): MongoDB session management & stateless user repository migration status and roadmap.
*   [agent/README.md](agent/README.md): Google ADK `QK_Agent` development, evaluation (`adk eval`), and Vertex AI Agent Engine deployment guide.

## Original Credits

*   Original Author: sywu (吳先祐)
*   Forked from: TonyQ (0.94 beta)
*   Remaster/Docker: gjchen.tw@gmail.com
