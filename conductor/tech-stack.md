# Tech Stack - QKMJ Refactoring

## Core Technologies
- **Programming Languages:**
  - **C17:** Primary language for the game client (`qkmjclient/` -> `qkmj`), GPS server & account tool (`qkmjserver/` -> `mjgps`, `mjrec`), shared protocol static library (`common/` -> `qkmj_common`), and standalone CLI utilities (`tools/` -> `kifu`, `ai_debug`, `sensei`).
  - **C++17:** Used for GoogleTest unit and integration test suites (`tests/`).
  - **Python 3.12+:** Used for the AI agent (`agent/`) and end-to-end integration test suites (`tests/integration/`).
- **User Interface:** **ncursesw** (Wide-character UTF-8 / Traditional Chinese TUI) and **ttyd** (WebSocket web terminal wrapper for Cloud Run).
- **Build System:** **CMake (>= 3.14)** with modular options (`BUILD_CLIENT`, `BUILD_SERVER`, `BUILD_TOOLS`, `BUILD_TESTING`, `GENERATE_AGENT_VERSION`) and `pkg-config`.
- **Database:** **MongoDB 7.0** (via `libmongoc-1.0` and `libbson-1.0`) for user accounts, active session tracking, game records, and AI/game trace logs.

## Libraries & Frameworks
- **Shared Protocol & JSON Processing:** **libcjson** powering NUL-terminated JSON packet framing (`common/protocol.c`, `common/protocol_def.h`).
- **Networking:** POSIX sockets + `poll()` (server event loop) and **libcurl** (C client HTTP/TLS communication with local ADK or Vertex AI Agent Engine).
- **AI Agent Stack (`agent/`):** **Google ADK (`google-adk>=1.25.0`)**, **Pydantic v2 (`pydantic>=2.10.0`)**, **Google GenAI SDK (`google-genai>=1.57.0`)**, and **Vertex AI Agent Engine (`google-cloud-aiplatform[adk,agent_engines]>=1.133.0`)**.
- **System Libraries:** `libm` (math), `libcrypt` (SHA-512 `crypt()` password hashing with legacy DES compatibility), `Threads`.

## Testing Stack
- **C++ Unit Tests (`ctest -L unit`, GoogleTest v1.17.0):** `AIClientTest` (`test_ai`), `LoggingTest` (`test_logging`), `ProtocolTest` (`test_protocol`), and `MahjongRulesTest` (`test_mahjong_rules`).
- **C++ MongoDB Integration Tests (`ctest -L integration`):** `SessionManagerTest` (`session_test`).
- **Python E2E Integration Tests (`tests/integration/`, stdlib `unittest`):** `test_mjgps_e2e.py` (real TCP `mjgps` + MongoDB lifecycle/security tests) and `test_ai_http_e2e.py` (real `libcurl` `ai_debug` + local mock ADK / Agent Engine HTTP server).
- **Python AI Agent Tests & Evaluations (`agent/tests/`):** `pytest` unit tests (`test_core.py`, `test_deploy.py`), `python -m agent.deploy --dry-run`, and `adk eval`.

## Infrastructure & DevOps
- **Containerization:** **Docker** (multi-stage Alpine builds in `Dockerfile.server` and `Dockerfile.client`) and **Docker Compose**.
- **Container Registry:** **Google Artifact Registry** (`asia-east1-docker.pkg.dev/<PROJECT_ID>/qkmj-repo`, replacing deprecated GCR `gcr.io`) and **GitHub Container Registry** (`ghcr.io`).
- **CI/CD:** **GitHub Actions** (`.github/workflows/ci.yml`: CMake/CTest + MongoDB 7.0 + Python integration tests, PR-safe Docker build/push, and Vertex AI Agent Engine CI/CD) and optional **Google Cloud Build** (`cloudbuild.yaml`, targeting Artifact Registry).
- **Infrastructure as Code:** **Terraform** (`terraform/`) provisioning Artifact Registry, internal-only GCE VM (`qkmj-server`, Container-Optimized OS) with restricted VPC firewall, Serverless VPC Access Connector, and Cloud Run v2 (`qkmj-client`, `3600s` timeout).
- **AI Hosting:** **Google Cloud Vertex AI Agent Engine** (`agent/deploy.py` with Workload Identity Federation).

## Development Environment
- **Target OS:** Portable across modern Unix-like environments (Linux, macOS).
- **Encoding:** **UTF-8** (Migrated from legacy Big-5).
