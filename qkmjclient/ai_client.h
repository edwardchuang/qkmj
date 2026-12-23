#ifndef AI_CLIENT_H
#define AI_CLIENT_H

#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif

// AI Action Types
typedef enum {
    AI_ACTION_NONE,
    AI_ACTION_DISCARD,
    AI_ACTION_EAT,
    AI_ACTION_PONG,
    AI_ACTION_KANG,
    AI_ACTION_WIN,
    AI_ACTION_PASS
} ai_action_t;

// AI Decision Structure
typedef struct {
    ai_action_t action;
    int card;           // Card to discard or primary card of meld
    int meld_cards[2];  // For eat: the other two cards (e.g., if eating 3, cards might be [1, 2])
} ai_decision_t;

// Phase types
typedef enum {
    AI_PHASE_DISCARD,
    AI_PHASE_CLAIM
} ai_phase_t;

/**
 * @brief 初始化 AI 客戶端（設定 CURL 與環境變數）。
 */
void ai_init(void);

/**
 * @brief 若環境變數設定 AI_MODE=auto，於登入與介面就緒後延遲啟用 AI 模式。
 */
void ai_maybe_auto_enable(void);

/**
 * @brief 清理 AI 客戶端資源（CURL 與除錯日誌檔案）。
 */
void ai_cleanup(void);

/**
 * @brief 檢查目前是否已啟用 AI 模式。
 * @return 已啟用回傳 1，否則回傳 0。
 */
int ai_is_enabled(void);

/**
 * @brief 取得目前的本地 AI Session ID。
 * @return Session ID 字串指標。
 */
const char* ai_get_session_id(void);

/**
 * @brief 取得目前的 AI 端點 URL。
 * @return 端點 URL 字串指標。
 */
const char* ai_get_endpoint(void);

/**
 * @brief 啟用或停用 AI 模式。
 * @param enabled 1 表示啟用，0 表示停用。
 */
void ai_set_enabled(int enabled);

/**
 * @brief 向遠端 AI 代理取得決策結果。
 *
 * @param phase 目前遊戲階段（出牌或吃碰槓胡）。
 * @param card 相關牌面編號（出牌階段為剛摸進的牌，吃碰槓胡階段為他家打出的牌）。
 * @param from_seat 打出該牌的玩家座位編號（自摸或出牌階段為 0）。
 * @return ai_decision_t 解析後的 AI 決策結構。
 */
ai_decision_t ai_get_decision(ai_phase_t phase, int card, int from_seat);

/**
 * @brief 將目前牌局狀態序列化為 JSON 字串。
 * @param phase 目前遊戲階段。
 * @param card 相關牌面編號。
 * @param from_seat 打出該牌的玩家座位編號。
 * @return 序列化後的 JSON 字串（呼叫端須使用 free() 釋放）。
 */
char* ai_serialize_state(ai_phase_t phase, int card, int from_seat);

/**
 * @brief 從遠端 AI 回應字串解析決策結果（支援多段思考回應、SSE、Markdown 區塊與直接 JSON）。
 * @param json_response AI 代理回傳的回應字串。
 * @return 解析後的決策結構。
 */
ai_decision_t ai_parse_decision(const char* json_response);

/**
 * @brief 啟用或停用 Reasoning Engine 模式（Vertex AI Agent Engine）。
 * @param enabled 1 表示啟用，0 表示停用。
 */
void ai_set_reasoning_engine(int enabled);

/**
 * @brief 設定 Vertex AI Agent Engine 的 Session 名稱（供連線註冊與單元測試使用）。
 * @param session_name Session ID 或資源名稱；傳入 NULL 或空字串則清除。
 */
void ai_set_gcp_session_name(const char* session_name);

/**
 * @brief 將內部遊戲狀態 JSON 包裝為遠端代理所需格式（本地 ADK 或 GCP Agent Engine）。
 * @param inner_json 序列化後的遊戲狀態 JSON 字串。
 * @return 包裝後的 cJSON 物件（呼叫端須使用 cJSON_Delete() 釋放）。
 */
cJSON* ai_serialize_request(const char* inner_json);

#endif  // AI_CLIENT_H
