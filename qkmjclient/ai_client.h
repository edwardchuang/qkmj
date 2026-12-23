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
 * @brief Initialize the AI client (CURL and environment configuration).
 */
void ai_init();

/**
 * @brief 若環境變數設定 AI_MODE=auto，於登入與介面就緒後延遲啟用 AI 模式。
 */
void ai_maybe_auto_enable(void);

/**
 * @brief Cleanup the AI client.
 */
void ai_cleanup();

/**
 * @brief Check if AI mode is enabled.
 * @return 1 if enabled, 0 otherwise.
 */
int ai_is_enabled();

/**
 * @brief Get the current AI session ID.
 * @return The session ID string.
 */
const char* ai_get_session_id();

/**
 * @brief Get the current AI endpoint URL.
 * @return The endpoint URL string.
 */
const char* ai_get_endpoint();

/**
 * @brief Enable or disable AI mode.
 * @param enabled 1 to enable, 0 to disable.
 */
void ai_set_enabled(int enabled);

/**
 * @brief Get a decision from the remote AI agent.
 * 
 * @param phase The current game phase (Discard or Claim).
 * @param card The relevant card (drawn card for discard phase, thrown card for claim phase).
 * @param from_seat Who threw the card (for claim phase).
 * @return ai_decision_t The decision structure.
 */
ai_decision_t ai_get_decision(ai_phase_t phase, int card, int from_seat);

/**
 * @brief Serialize the current game state to JSON string.
 * @param phase The current game phase.
 * @param card The relevant card.
 * @param from_seat The seat index of the player who discarded the card.
 * @return Serialized JSON string (must be freed).
 */
char* ai_serialize_state(ai_phase_t phase, int card, int from_seat);

/**
 * @brief Parse the AI decision from JSON response.
 * @param json_response The JSON string from AI agent.
 * @return The parsed decision.
 */
ai_decision_t ai_parse_decision(const char* json_response);

/**
 * @brief Enable or disable Reasoning Engine mode (GCP Agent Engine).
 * @param enabled 1 to enable, 0 to disable.
 */
void ai_set_reasoning_engine(int enabled);

/**
 * @brief Wrap the inner JSON payload into the format required by the remote agent (local or GCP Agent Engine).
 * @param inner_json The serialized game state JSON.
 * @return Wrapped JSON object (must be deleted).
 */
cJSON* ai_serialize_request(const char* inner_json);

#endif // AI_CLIENT_H