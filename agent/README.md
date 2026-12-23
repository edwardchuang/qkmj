# QKMJ AI Agent (`QK_Agent`)

本目錄包含 QKMJ 台灣 16 張麻將 AI 對戰代理程式，採用 **Google Agent Development Kit (ADK)** 與 **Vertex AI Agent Engine** 現代化架構建置，並與 C 語言客戶端 `qkmjclient/ai_client.c` 維持完整傳輸協定相容。

## 模組架構 (Architecture)

```text
agent/
├── __init__.py          # 套件匯出介面 (root_agent, app, build_root_agent, AgentConfig, resolve_git_hash)
├── config.py            # AgentConfig 環境變數組態與 resolve_git_hash() 版本解析
├── schemas.py           # Pydantic v2 領域模型 (MahjongDecision, GameState) 與牌型/吃牌驗證工具
├── prompts.py           # 台灣 16 張麻將策略提示詞 (MAHJONG_INSTRUCTION) 與決策範例
├── callbacks.py         # ADK before/after model guardrails（狀態擷取、合法性驗證、非法動作自動修復）
├── agent.py             # LlmAgent (Gemini 3 + BuiltInPlanner + output_schema) 與 ADK App / EventsCompactionConfig
├── deploy.py            # Vertex AI Agent Engine 部署、原地更新 (idempotent update)、舊版清理與 --dry-run
├── eval_config.json     # ADK 評測門檻與平行度設定
├── requirements.txt     # 執行期與評測相依套件清單
├── sample/              # 麻將對局評測資料集 (*.evalset.json)
└── tests/               # 離線單元測試 (test_core.py, test_deploy.py)
```

### 核心設計重點

- **結構化輸出 (`schemas.py` + `agent.py`)**：透過 `LlmAgent(output_schema=MahjongDecision)` 搭配低溫度 `GenerateContentConfig`，強制輸出精準 JSON 決策格式（`discard` / `eat` / `pong` / `kang` / `win` / `pass`）。
- **確定性防呆回呼 (`callbacks.py`)**：
  - `before_model_callback` (`capture_game_state_callback`)：擷取本回合 `GameState` 寫入 session state。
  - `after_model_callback` (`validate_and_repair_decision_callback`)：保留 `thought` 思考片段，驗證模型輸出在 `discard` 與 `claim` 階段的物理合法性（包含吃牌順子與手牌持有檢查），遇到幻覺或非法出牌時自動修復為最優合法動作，並正規化為緊湊 JSON 以相容 `qkmjclient/ai_client.c`。
- **長局脈絡壓縮 (`agent.py`)**：以 ADK `App` 搭配 `EventsCompactionConfig` 控制多巡對局的上下文長度與延遲。
- **Gemini 3 Global 端點封裝 (`deploy.py`)**：`GlobalAdkApp` 繼承自 `AdkApp`，於 `set_up()`、`query()`、`stream_query()` 與 `async_stream_query()` 統一設定 `GOOGLE_CLOUD_LOCATION="global"` 與 `GOOGLE_GENAI_USE_VERTEXAI="TRUE"`，同時保留 `async_create_session`、`:query` 與 `:streamQuery` 相容性。

## 環境設定與本地測試 (Local Development & Testing)

建議使用 **Python 3.12+** 建立虛擬環境並安裝相依套件：

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install --upgrade pip
pip install -r agent/requirements.txt pytest
```

### 1. 執行離線單元測試 (`pytest` / `unittest`)

不需要任何 GCP 憑證或外部網路連線即可完整驗證 Schema、Guardrail Callback、Evalset 合法性與部署腳本邏輯：

```bash
# 使用 pytest
pytest agent/tests -v

# 或使用 Python 內建 unittest
python3 -m unittest discover -s agent/tests -v
```

### 2. 本地啟動 ADK Web / API Server 互動除錯

請於**專案根目錄**執行，確保 ADK 的 `appName` 與 `qkmjclient/ai_client.c` 預期的 `"agent"` 一致：

```bash
# 啟用 Vertex AI 與 Gemini 3 global 端點
export GOOGLE_GENAI_USE_VERTEXAI=TRUE
export GOOGLE_CLOUD_PROJECT="<your-gcp-project-id>"
export GOOGLE_CLOUD_LOCATION="global"

# 啟動互動式 Web UI（預設 http://localhost:8000）
adk web

# 或啟動 API Server 供本地 qkmjclient 連線測試
adk api_server --port 8000
```

搭配本地 `qkmj` 客戶端連線：

```bash
AI_MODE=auto AI_ENDPOINT=http://localhost:8000 AI_DEBUG=1 ./build/qkmj
```

### 3. 執行 ADK 評測 (`adk eval`)

評測設定位於 `agent/eval_config.json`（僅啟用 `response_match_score >= 0.9` 與 `parallelism: 4`）：

```bash
adk eval agent agent/sample/*.evalset.json \
  --config_file_path=agent/eval_config.json \
  --print_detailed_results
```

## 環境變數說明 (Environment Variables)

### Agent 執行期設定

| 環境變數 | 預設值 | 說明 |
| :--- | :--- | :--- |
| `QK_AGENT_MODEL` | `gemini-3-flash-preview` | 使用的 Gemini 模型名稱 |
| `QK_THINKING_LEVEL` | `MINIMAL` | Gemini 3 推理深度（`MINIMAL` / `LOW` / `MEDIUM` / `HIGH`） |
| `QK_INCLUDE_THOUGHTS` | `true` | 是否於模型回應中保留思考過程 (`thought` parts) |
| `QK_AGENT_TEMPERATURE` | `0.1` | 模型取樣溫度，數值愈低決策愈穩定 |
| `QK_MAX_OUTPUT_TOKENS` | `1024` | 單次決策輸出 token 上限 |
| `QK_COMPACTION_INTERVAL` | `6` | ADK `EventsCompactionConfig` 壓縮觸發間隔 |
| `QK_COMPACTION_OVERLAP` | `2` | ADK `EventsCompactionConfig` 重疊保留事件數 |
| `GIT_HASH` | 自動解析 | 寫入 Agent description 與遠端容器的版本短雜湊（避免顯示 `[unknown]`） |

### Vertex AI Agent Engine 部署設定

| 環境變數 | 對應 CLI 參數 | 說明 |
| :--- | :--- | :--- |
| `GCP_PROJECT_ID` / `GOOGLE_CLOUD_PROJECT` | `--project` | 目標 GCP Project ID（正式部署必填） |
| `GCP_REGION` / `GOOGLE_CLOUD_LOCATION` | `--location` | Agent Engine 部署區域（預設 `us-central1`，CI 使用 `asia-east1`） |
| `GCS_STAGING_BUCKET` | `--staging-bucket` | 用於上傳程式碼與封裝檔的 GCS Bucket（須以 `gs://` 開頭，正式部署必填） |
| `AGENT_ENGINE_RESOURCE_NAME` / `AI_AGENTENGINE_RESOURCEID` | `--resource-name` | 若提供既有資源名稱或 ID，將執行 **idempotent 原地更新** 而非建立新資源 |
| `GOOGLE_GENAI_USE_VERTEXAI` | — | 固定於遠端容器注入 `"TRUE"` |
| `GEMINI_MODEL_LOCATION` | — | 固定於遠端容器注入 `"global"` |

## 部署至 Vertex AI Agent Engine (Deployment)

### 1. 預覽部署計畫（Dry Run，不呼叫 GCP API）

```bash
python3 -m agent.deploy --dry-run \
  --project "<your-gcp-project-id>" \
  --location "asia-east1" \
  --staging-bucket "gs://<your-staging-bucket>"
```

### 2. 建立新 Agent Engine 並自動清理舊版本

建立完成後會自動比對 `display_name="QK_Agent"` 並保留最近 3 個版本（可用 `--keep-count` 調整）：

```bash
python3 -m agent.deploy \
  --project "<your-gcp-project-id>" \
  --location "asia-east1" \
  --staging-bucket "gs://<your-staging-bucket>" \
  --keep-count 3
```

### 3. 原地更新既有 Agent Engine (Idempotent Update)

提供完整 resource name 或短 ID 即可原地更新，保留固定 Endpoint URL 不變，且不需重複清理資源：

```bash
# 使用完整 resource name
python3 -m agent.deploy \
  --project "<your-gcp-project-id>" \
  --location "asia-east1" \
  --staging-bucket "gs://<your-staging-bucket>" \
  --resource-name "projects/<project>/locations/asia-east1/reasoningEngines/<resource-id>"

# 或透過環境變數指定
export AGENT_ENGINE_RESOURCE_NAME="projects/<project>/locations/asia-east1/reasoningEngines/<resource-id>"
python3 -m agent.deploy
```

### 4. 讓 `qkmjclient` 連線至已部署的 Agent Engine

```bash
export AI_MODE=auto
export AI_AGENTENGINE_PROJECTID="<your-gcp-project-id>"
export AI_AGENTENGINE_REGION="asia-east1"
export AI_AGENTENGINE_RESOURCEID="<resource-id>"
export AI_TOKEN="$(gcloud auth print-access-token)"
./build/qkmj
```

## CI/CD 自動化流程

`.github/workflows/ci.yml` 中的 `agent-ci-cd` job 採用 Python 3.12：

1. **每次 PR 與 Push（無需 GCP Secret）**：自動執行 `pytest agent/tests -v` 與 `python -m agent.deploy --dry-run`，即時攔截 Schema、Callback、Evalset 或部署腳本迴歸問題。
2. **推送至 `main` / `master`（且已設定 GCP Secrets）**：自動解析 7 碼 `GIT_HASH`、執行 `adk eval` 評測，並透過 `python -m agent.deploy` 部署或原地更新 Agent Engine（若設定 repository variable/secret `AGENT_ENGINE_RESOURCE_NAME`）。
