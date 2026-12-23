#include "ai_client.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <curl/curl.h>
#include "qkmj.h"
#include "protocol.h"
#include "protocol_def.h"

static int ai_enabled = 0;
static int ai_auto_mode = 0;
static int ai_debug_enabled = 0;
static int is_reasoning_engine = 0;
static int curl_initialized = 0;
static char ai_endpoint[512] = "http://localhost:8000";
static char ai_session_id[40] = "";
static char ai_gcp_session_name[512] = "";
static char ai_auth_token[4096] = "";
static FILE *ai_debug_fp = NULL;

/* 避免使用 printf 干擾 ncurses 終端畫面，改輸出至 AI_DEBUG_LOG 檔案或 stderr */
#define AI_LOG(...)                                           \
  do {                                                        \
    if (ai_debug_enabled) {                                   \
      FILE *ai_log_fp_ = ai_debug_fp ? ai_debug_fp : stderr;  \
      fprintf(ai_log_fp_, __VA_ARGS__);                       \
      fflush(ai_log_fp_);                                     \
    }                                                         \
  } while (0)

#define AI_ERR(...)                                          \
  do {                                                       \
    FILE *ai_err_fp_ = ai_debug_fp ? ai_debug_fp : stderr;   \
    fprintf(ai_err_fp_, __VA_ARGS__);                        \
    fflush(ai_err_fp_);                                      \
  } while (0)

struct memory {
  char *response;
  size_t size;
};

static size_t write_callback(void *data, size_t size, size_t nmemb, void *userp);

/* 不分大小寫字串比對，避免 C17 嚴格模式相依非標準 strcasecmp */
static int ai_str_ieq(const char *a, const char *b) {
    if (a == NULL || b == NULL) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* 設定 TLS 憑證與主機名稱驗證；預設啟用，僅於明確指定 AI_INSECURE_TLS=1 時停用 */
static void ai_configure_tls(CURL *curl) {
    const char *env_insecure = getenv("AI_INSECURE_TLS");
    if (env_insecure != NULL && strcmp(env_insecure, "1") == 0) {
        AI_LOG("[AI DEBUG] Warning: TLS verification disabled via AI_INSECURE_TLS=1\n");
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    } else {
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    }
}

static void ai_refresh_token(void) {
    if (!is_reasoning_engine) return;

    struct memory chunk = {NULL, 0};
    CURL *curl = curl_easy_init();
    struct curl_slist *headers = NULL;

    if (curl) {
        AI_LOG("[AI DEBUG] Attempting to fetch token from Metadata Server...\n");
        headers = curl_slist_append(headers, "Metadata-Flavor: Google");
        curl_easy_setopt(curl, CURLOPT_URL, "http://metadata.google.internal/computeMetadata/v1/instance/service-accounts/default/token");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L); 

        if (curl_easy_perform(curl) == CURLE_OK && chunk.response) {
            cJSON *json = cJSON_Parse(chunk.response);
            if (json) {
                cJSON *token = cJSON_GetObjectItem(json, "access_token");
                if (cJSON_IsString(token)) {
                    strncpy(ai_auth_token, token->valuestring, sizeof(ai_auth_token) - 1);
                    ai_auth_token[sizeof(ai_auth_token) - 1] = '\0';
                    AI_LOG("[AI DEBUG] Token refreshed via Metadata Server\n");
                }
                cJSON_Delete(json);
            }
        } else {
            AI_LOG("[AI DEBUG] Metadata Server unreachable. AI_TOKEN will be used if provided.\n");
        }
        curl_easy_cleanup(curl);
        curl_slist_free_all(headers);
    }
    if (chunk.response) free(chunk.response);
}

/* 傳送 AI 追蹤日誌至 GPS 伺服器 (MongoDB) */
static void ai_send_log_to_server(const char* type, cJSON* req, cJSON* resp, const char* err) {
    if (!ai_session_id[0] || gps_sockfd <= 0) return;

    cJSON *log = cJSON_CreateObject();
    if (!log) return;
    cJSON_AddStringToObject(log, "level", "ai_trace");
    cJSON_AddNumberToObject(log, "timestamp", (double)time(NULL) * 1000.0);
    cJSON_AddStringToObject(log, "session_id", ai_session_id);
    cJSON_AddStringToObject(log, "user_id", (char*)my_name);
    cJSON_AddStringToObject(log, "type", type);
    
    if (req) cJSON_AddItemToObject(log, "request", cJSON_Duplicate(req, 1));
    if (resp) cJSON_AddItemToObject(log, "response", cJSON_Duplicate(resp, 1));
    if (err) cJSON_AddStringToObject(log, "error", err);

    /* 使用 send_json 傳送 AI 追蹤日誌 (MSG_LOG_TRACE) */
    send_json(gps_sockfd, MSG_LOG_TRACE, log);
}

static size_t write_callback(void *data, size_t size, size_t nmemb, void *userp) {
  size_t realsize = size * nmemb;
  struct memory *mem = (struct memory *)userp;
 
  char *ptr = realloc(mem->response, mem->size + realsize + 1);
  if(ptr == NULL) return 0;  /* out of memory */
 
  mem->response = ptr;
  memcpy(&(mem->response[mem->size]), data, realsize);
  mem->size += realsize;
  mem->response[mem->size] = 0;
  
  // Debug log: print response chunk safely using precision specifier
  AI_LOG("[AI DEBUG] Received chunk: %.*s\n", (int)realsize, (char*)data);
 
  return realsize;
}

static void generate_session_id(void) {
    srand((unsigned int)time(NULL) ^ (unsigned int)rand());
    snprintf(ai_session_id, sizeof(ai_session_id),
        "%04x%04x-%04x-%04x-%04x-%04x%04x%04x",
        rand() & 0xFFFF, rand() & 0xFFFF,
        rand() & 0xFFFF,
        ((rand() & 0x0FFF) | 0x4000), // Version 4
        ((rand() & 0x3FFF) | 0x8000), // Variant 1
        rand() & 0xFFFF, rand() & 0xFFFF, rand() & 0xFFFF);
    AI_LOG("[AI DEBUG] Generated Session ID: %s\n", ai_session_id);
}

static chtype ai_save_buf[3][20];
static int ai_saved = 0;

static void show_ai_thinking(void) {
    if (!stdscr) return;
    if (ai_saved) return;

    int x = 30, y = 11;
    int w = 20, h = 3;
    int i, j;

    for (j = 0; j < h; j++) {
        for (i = 0; i < w; i++) {
            ai_save_buf[j][i] = mvwinch(stdscr, y + j, x + i);
        }
    }
    ai_saved = 1;

    wmvaddstr(stdscr, y, x,   "+------------------+");
    
    attron(A_REVERSE | A_BOLD);
    wmvaddstr(stdscr, y+1, x, "|  AI Thinking...  |");
    attroff(A_REVERSE | A_BOLD);
    
    wmvaddstr(stdscr, y+2, x, "+------------------+");
    wrefresh(stdscr);
}

static void hide_ai_thinking(void) {
    if (!stdscr || !ai_saved) return;

    int x = 30, y = 11;
    int w = 20, h = 3;
    int i, j;

    for (j = 0; j < h; j++) {
        for (i = 0; i < w; i++) {
            mvwaddch(stdscr, y + j, x + i, ai_save_buf[j][i]);
        }
    }
    ai_saved = 0;
    wrefresh(stdscr);
}

static int ai_register_session(void) {
    CURL *curl;
    CURLcode res;
    char url[1024];
    char *encoded_name;
    int success = 0;
    struct curl_slist *headers = NULL;
    struct memory chunk = {NULL, 0};

    if (!ai_session_id[0]) return 0;

    if (is_reasoning_engine) {
        /* 重新註冊前清除舊的 Agent Engine Session 名稱 */
        ai_gcp_session_name[0] = '\0';
    }

    curl = curl_easy_init();
    if (curl) {
        // Both use the same base URL logic, but Reasoning Engine uses :query endpoint
        strncpy(url, ai_endpoint, sizeof(url) - 1);
        url[sizeof(url) - 1] = '\0';
        
        if (!is_reasoning_engine) {
            encoded_name = curl_easy_escape(curl, (char*)my_name, 0);
            snprintf(url, sizeof(url), "%s/apps/agent/users/%s/sessions/%s", 
                     ai_endpoint, encoded_name ? encoded_name : "unknown", ai_session_id);
            if (encoded_name) curl_free(encoded_name);
            AI_LOG("[AI DEBUG] Registering Local Session. URL: %s\n", url);
        } else {
            // Fix: Registration must use :query even if decision uses :streamQuery.
            // Also strip query parameters like ?alt=sse for the registration call.
            char *sq = strstr(url, ":streamQuery");
            if (sq) {
                size_t remaining = sizeof(url) - (size_t)(sq - url);
                snprintf(sq, remaining, ":query");
            } else {
                // Ensure it has :query if it's missing (GCP requirement for method dispatch)
                char *q_method = strstr(url, ":query");
                if (q_method == NULL) {
                    char *q = strchr(url, '?');
                    if (q) *q = '\0'; /* 去除查詢參數 */
                    size_t url_len = strlen(url);
                    if (url_len < sizeof(url) - 1) {
                        snprintf(url + url_len, sizeof(url) - url_len, ":query");
                    }
                } else {
                    // Strip params after :query
                    char *q = strchr(q_method, '?');
                    if (q) *q = '\0';
                }
            }
            AI_LOG("[AI DEBUG] Creating Agent Engine Session. URL: %s\n", url);
        }

        if (is_reasoning_engine && ai_auth_token[0]) {
            char auth_hdr[4200];
            snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", ai_auth_token);
            headers = curl_slist_append(headers, auth_hdr);
        }
        headers = curl_slist_append(headers, "Content-Type: application/json");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        
        char *reg_data = NULL;
        cJSON *reg_root = NULL;

        if (is_reasoning_engine) {
            reg_root = cJSON_CreateObject();
            cJSON_AddStringToObject(reg_root, "class_method", "async_create_session");
            cJSON *input_obj = cJSON_CreateObject();
            cJSON_AddStringToObject(input_obj, "user_id", (char*)my_name);
            cJSON_AddItemToObject(reg_root, "input", input_obj);
            reg_data = cJSON_PrintUnformatted(reg_root);
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, reg_data);
        } else {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "{}");
        }

        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);
        ai_configure_tls(curl);

        show_ai_thinking();
        res = curl_easy_perform(curl);
        hide_ai_thinking();

        long response_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);

        if (reg_data) free(reg_data);
        if (reg_root) cJSON_Delete(reg_root);

        if (res == CURLE_OK && response_code >= 200 && response_code < 300) {
            if (is_reasoning_engine) {
                cJSON *json = chunk.response ? cJSON_Parse(chunk.response) : NULL;
                if (json) {
                    // Agent Engine returns the session resource name in the "output" field
                    cJSON *output = cJSON_GetObjectItem(json, "output");
                    if (cJSON_IsString(output)) {
                        strncpy(ai_gcp_session_name, output->valuestring, sizeof(ai_gcp_session_name) - 1);
                        ai_gcp_session_name[sizeof(ai_gcp_session_name) - 1] = '\0';
                        success = 1;
                        AI_LOG("[AI DEBUG] Agent Engine Session Created: %s\n", ai_gcp_session_name);
                    } else if (cJSON_IsObject(output)) {
                        // Some reasoning engines might return an object with a session ID
                        char *obj_str = cJSON_PrintUnformatted(output);
                        AI_LOG("[AI DEBUG] Agent Engine returned object output: %s\n", obj_str ? obj_str : "(null)");
                        
                        cJSON *sid = cJSON_GetObjectItem(output, "session_id");
                        if (!sid) sid = cJSON_GetObjectItem(output, "session");
                        if (!sid) sid = cJSON_GetObjectItem(output, "id");
                        
                        if (sid && cJSON_IsString(sid)) {
                            strncpy(ai_gcp_session_name, sid->valuestring, sizeof(ai_gcp_session_name) - 1);
                            ai_gcp_session_name[sizeof(ai_gcp_session_name) - 1] = '\0';
                            success = 1;
                            AI_LOG("[AI DEBUG] Session name extracted from object: %s\n", ai_gcp_session_name);
                        } else if (obj_str) {
                            // Fallback: use the whole object string as the session name if it fits
                            strncpy(ai_gcp_session_name, obj_str, sizeof(ai_gcp_session_name) - 1);
                            ai_gcp_session_name[sizeof(ai_gcp_session_name) - 1] = '\0';
                            success = 1; 
                        }
                        if (obj_str) free(obj_str);
                    } else {
                        AI_ERR("[AI ERROR] Agent Engine response missing string/object 'output' field\n");
                        AI_LOG("[AI DEBUG] Full Response: %s\n", chunk.response ? chunk.response : "(empty)");
                    }
                    cJSON_Delete(json);
                } else {
                    AI_ERR("[AI ERROR] Failed to parse Agent Engine JSON response\n");
                    AI_LOG("[AI DEBUG] Raw Response: %s\n", chunk.response ? chunk.response : "(empty)");
                }
            } else {
                success = 1;
                AI_LOG("[AI DEBUG] Local Session Registered (HTTP %ld)\n", response_code);
            }
        } else {
            AI_ERR("[AI ERROR] AI Registration failed. HTTP %ld, CURL code %d\n", response_code, res);
            if (chunk.response) {
                AI_LOG("[AI DEBUG] Failure Response: %s\n", chunk.response);
            }
            
            // Special case: if we get 404 on local registration, maybe the backend doesn't support it.
            // For local development, we might want to "fail upward" if the endpoint exists but path doesn't.
            if (!is_reasoning_engine && response_code == 404) {
                AI_LOG("[AI DEBUG] 404 detected on registration. Proceeding anyway (Local Fallback).\n");
                success = 1; 
            }
        }
        
        cJSON *req_json = cJSON_CreateObject();
        cJSON_AddStringToObject(req_json, "url", url);
        cJSON_AddNumberToObject(req_json, "http_code", (double)response_code);
        
        cJSON *resp_body = NULL;
        if (chunk.response) {
            resp_body = cJSON_Parse(chunk.response);
            if (!resp_body) resp_body = cJSON_CreateString(chunk.response);
        }

        if (!success) {
            AI_ERR("[AI ERROR] AI Registration failed: %s\n", res == CURLE_OK ? "Invalid Response" : curl_easy_strerror(res));
            ai_send_log_to_server("registration", req_json, resp_body, curl_easy_strerror(res));
        } else {
            ai_send_log_to_server("registration", req_json, resp_body, NULL);
        }
        
        if (resp_body) cJSON_Delete(resp_body);
        
        cJSON_Delete(req_json);
        curl_easy_cleanup(curl);
        if (headers) curl_slist_free_all(headers);
        if (chunk.response) free(chunk.response);
    }
    return success;
}

void ai_init(void) {
    const char *env_mode = getenv("AI_MODE");
    const char *env_endpoint = getenv("AI_ENDPOINT");
    const char *env_ae_region = getenv("AI_AGENTENGINE_REGION");
    const char *env_ae_projectid = getenv("AI_AGENTENGINE_PROJECTID");
    const char *env_ae_reid = getenv("AI_AGENTENGINE_RESOURCEID");
    const char *env_token = getenv("AI_TOKEN");
    const char *env_debug = getenv("AI_DEBUG");
    const char *env_debug_log = getenv("AI_DEBUG_LOG");

    /* 重新初始化前先重置模式旗標並關閉既有除錯日誌檔案 */
    is_reasoning_engine = 0;
    if (ai_debug_fp != NULL && ai_debug_fp != stderr) {
        fclose(ai_debug_fp);
        ai_debug_fp = NULL;
    }

    if (env_debug_log != NULL && env_debug_log[0] != '\0') {
        FILE *fp = fopen(env_debug_log, "a");
        if (fp != NULL) {
            ai_debug_fp = fp;
        } else {
            ai_debug_fp = stderr;
            fprintf(stderr, "[AI ERROR] Failed to open AI_DEBUG_LOG '%s', falling back to stderr\n",
                    env_debug_log);
        }
    } else {
        ai_debug_fp = stderr;
    }
    
    if (env_ae_region && env_ae_projectid && env_ae_reid) {
        snprintf(ai_endpoint, sizeof(ai_endpoint), 
                 "https://%s-aiplatform.googleapis.com/v1/projects/%s/locations/%s/reasoningEngines/%s:query",
                 env_ae_region, env_ae_projectid, env_ae_region, env_ae_reid);
        is_reasoning_engine = 1;
    } else if (env_endpoint) {
        strncpy(ai_endpoint, env_endpoint, sizeof(ai_endpoint) - 1);
        ai_endpoint[sizeof(ai_endpoint) - 1] = '\0';
        
        // Check if explicitly provided endpoint is a reasoning engine using strstr
        // to handle URLs with query parameters like ?alt=sse
        if (strstr(ai_endpoint, ":query") != NULL || strstr(ai_endpoint, ":streamQuery") != NULL) {
            is_reasoning_engine = 1;
        }
    } else {
        strncpy(ai_endpoint, "http://localhost:8000", sizeof(ai_endpoint) - 1);
        ai_endpoint[sizeof(ai_endpoint) - 1] = '\0';
    }

    if (env_token) {
        strncpy(ai_auth_token, env_token, sizeof(ai_auth_token) - 1);
        ai_auth_token[sizeof(ai_auth_token) - 1] = '\0';
    }
    
    ai_debug_enabled =
        (env_debug && (strcmp(env_debug, "1") == 0 || ai_str_ieq(env_debug, "true"))) ? 1 : 0;
    
    if (is_reasoning_engine) {
        ai_refresh_token();
    }
    
    AI_LOG("[AI DEBUG] AI Init. Endpoint: %s\n", ai_endpoint);
    if (is_reasoning_engine) AI_LOG("[AI DEBUG] Mode: Reasoning Engine\n");
    if (ai_auth_token[0]) AI_LOG("[AI DEBUG] Auth Token: Loaded\n");

    if (!curl_initialized) {
        curl_global_init(CURL_GLOBAL_ALL);
        curl_initialized = 1;
    }

    /* 僅記錄自動模式旗標，待登入與介面初始化完成後再由 ai_maybe_auto_enable() 啟用 */
    ai_auto_mode = (env_mode && strcmp(env_mode, "auto") == 0) ? 1 : 0;
}

void ai_maybe_auto_enable(void) {
    if (ai_auto_mode && !ai_enabled) {
        AI_LOG("[AI DEBUG] Auto mode detected. Enabling AI...\n");
        ai_set_enabled(1);
    }
}

void ai_cleanup(void) {
    if (curl_initialized) {
        curl_global_cleanup();
        curl_initialized = 0;
    }
    if (ai_debug_fp != NULL && ai_debug_fp != stderr) {
        fclose(ai_debug_fp);
        ai_debug_fp = NULL;
    }
}

int ai_is_enabled(void) {
    return ai_enabled;
}

const char* ai_get_session_id(void) {
    return ai_session_id;
}

const char* ai_get_endpoint(void) {
    return ai_endpoint;
}

void ai_set_enabled(int enabled) {
    AI_LOG("[AI DEBUG] Setting AI enabled: %d\n", enabled);
    if (enabled && !ai_enabled) {
        generate_session_id();
        if (ai_register_session()) {
            char msg[256];
            snprintf(msg, sizeof(msg), "AI Session Created: %s", ai_session_id);
            display_comment(msg);
            ai_enabled = 1; /* Only enable if registration succeeded */
        } else {
            display_comment("AI Session Registration Failed!");
            ai_enabled = 0;
        }
    } else if (!enabled) {
        ai_enabled = 0;
    }
}

/* 輔助函式：將單一座位玩家狀態序列化並加入 players 陣列 */
static void add_player_state(cJSON *players_array, int seat_idx) {
    cJSON *player_obj = cJSON_CreateObject();
    int i;
    cJSON *hand_array, *meld_array, *discard_array, *flower_array;

    if (!player_obj || seat_idx < 1 || seat_idx > 4) {
        if (player_obj) cJSON_Delete(player_obj);
        return;
    }

    cJSON_AddNumberToObject(player_obj, "seat", seat_idx);
    cJSON_AddNumberToObject(player_obj, "score", player[table[seat_idx]].money);
    cJSON_AddBoolToObject(player_obj, "is_me", (seat_idx == my_sit));

    if (seat_idx == my_sit) {
        hand_array = cJSON_CreateArray();
        for (i = 0; i < pool[seat_idx].num; i++) {
            cJSON_AddItemToArray(hand_array, cJSON_CreateNumber((unsigned char)pool[seat_idx].card[i]));
        }
        cJSON_AddItemToObject(player_obj, "hand", hand_array);
    } else {
        cJSON_AddNumberToObject(player_obj, "hand_count", pool[seat_idx].num);
    }

    /* 已公開的副露（吃/碰/明槓/暗槓/加槓） */
    meld_array = cJSON_CreateArray();
    for (i = 0; i < pool[seat_idx].out_card_index; i++) {
        cJSON *meld = cJSON_CreateObject();
        int type = pool[seat_idx].out_card[i][0];
        if (type == 1 || type == 2 || type == 3 || type == 11 || type == 12) {
            cJSON_AddNumberToObject(meld, "type", type);
            cJSON_AddNumberToObject(meld, "card", (unsigned char)pool[seat_idx].out_card[i][1]);
            cJSON_AddItemToArray(meld_array, meld);
        } else {
            cJSON_Delete(meld);
        }
    }
    cJSON_AddItemToObject(player_obj, "melds", meld_array);

    /* 該座位已打出的牌（牌河紀錄） */
    discard_array = cJSON_CreateArray();
    int discard_count = pool[seat_idx].discard_count;
    if (discard_count > POOL_MAX_DISCARDS) {
        discard_count = POOL_MAX_DISCARDS;
    }
    for (i = 0; i < discard_count; i++) {
        cJSON_AddItemToArray(discard_array,
                             cJSON_CreateNumber((unsigned char)pool[seat_idx].discards[i]));
    }
    cJSON_AddItemToObject(player_obj, "discards", discard_array);

    /* 已補花紀錄 */
    flower_array = cJSON_CreateArray();
    for (i = 0; i < 8; i++) {
        if (pool[seat_idx].flower[i]) cJSON_AddItemToArray(flower_array, cJSON_CreateNumber(i));
    }
    cJSON_AddItemToObject(player_obj, "flowers", flower_array);

    cJSON_AddItemToArray(players_array, player_obj);
}

void ai_set_reasoning_engine(int enabled) {
    is_reasoning_engine = enabled;
}

void ai_set_gcp_session_name(const char* session_name) {
    if (session_name == NULL || session_name[0] == '\0') {
        ai_gcp_session_name[0] = '\0';
        return;
    }
    strncpy(ai_gcp_session_name, session_name, sizeof(ai_gcp_session_name) - 1);
    ai_gcp_session_name[sizeof(ai_gcp_session_name) - 1] = '\0';
}

char* ai_serialize_state(ai_phase_t phase, int card, int from_seat) {
    cJSON *root, *context, *event, *players, *legal;
    char *json_payload;
    int i;

    // Build JSON
    root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "cmd", "decision");
    cJSON_AddStringToObject(root, "user_id", (char*)my_name);
    
    // Note: session_id is now sent in the wrapper, but we can keep it here too if useful for debugging
    if (ai_session_id[0] != '\0') {
        cJSON_AddStringToObject(root, "session_id", ai_session_id);
    }

    // Context
    context = cJSON_CreateObject();
    cJSON_AddNumberToObject(context, "round_wind", info.wind);
    cJSON_AddNumberToObject(context, "dealer", info.dealer);
    cJSON_AddNumberToObject(context, "my_seat", my_sit);
    cJSON_AddNumberToObject(context, "turn_seat", turn);
    cJSON_AddNumberToObject(context, "remain_cards", 144 - card_point);
    cJSON_AddStringToObject(context, "phase", phase == AI_PHASE_DISCARD ? "discard" : "claim");
    cJSON_AddItemToObject(root, "context", context);

    // Event
    event = cJSON_CreateObject();
    cJSON_AddNumberToObject(event, "new_card", card);
    if (phase == AI_PHASE_CLAIM) {
        cJSON_AddNumberToObject(event, "from_seat", from_seat);
    }
    cJSON_AddItemToObject(root, "event", event);

    // Players
    players = cJSON_CreateArray();
    for (i = 1; i <= 4; i++) {
        if (table[i]) add_player_state(players, i);
    }
    cJSON_AddItemToObject(root, "players", players);

    // Legal Actions
    legal = cJSON_CreateObject();
    if (phase == AI_PHASE_DISCARD) {
        cJSON_AddBoolToObject(legal, "can_discard", 1);
        cJSON_AddBoolToObject(legal, "can_win", check_flag[my_sit][4]); 
        cJSON_AddBoolToObject(legal, "can_kang", check_flag[my_sit][3]);
    } else {
        cJSON_AddBoolToObject(legal, "can_eat", check_flag[my_sit][1]);
        cJSON_AddBoolToObject(legal, "can_pong", check_flag[my_sit][2]);
        cJSON_AddBoolToObject(legal, "can_kang", check_flag[my_sit][3]);
        cJSON_AddBoolToObject(legal, "can_win", check_flag[my_sit][4]);
    }
    cJSON_AddItemToObject(root, "legal_actions", legal);

    json_payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return json_payload;
}

/* 檢查 JSON 物件是否包含有效的字串型別 "action" 欄位 */
static int ai_has_valid_action(const cJSON *obj) {
    if (!cJSON_IsObject(obj)) return 0;
    const cJSON *action_item = cJSON_GetObjectItem(obj, "action");
    return (action_item != NULL && cJSON_IsString(action_item));
}

/* 略過開頭的空白與可選 Markdown 程式碼區塊標記 (```json 或 ```) */
static const char* ai_skip_markdown_fence(const char *p) {
    if (p == NULL) return NULL;
    while (*p && isspace((unsigned char)*p)) p++;
    if (strncmp(p, "```", 3) == 0) {
        p += 3;
        if (tolower((unsigned char)p[0]) == 'j' &&
            tolower((unsigned char)p[1]) == 's' &&
            tolower((unsigned char)p[2]) == 'o' &&
            tolower((unsigned char)p[3]) == 'n') {
            p += 4;
        }
        while (*p && isspace((unsigned char)*p)) p++;
    }
    return p;
}

/* 從純文字或內含 Markdown 程式碼區塊的字串中擷取合法的 AI 決策 JSON 物件 */
static cJSON* ai_extract_decision_from_text(const char *text) {
    if (text == NULL) return NULL;

    const char *p = ai_skip_markdown_fence(text);
    cJSON *parsed = cJSON_Parse(p);
    if (parsed != NULL) {
        if (ai_has_valid_action(parsed)) return parsed;
        cJSON_Delete(parsed);
    }

    /* 若開頭夾雜說明文字，搜尋內嵌之 Markdown 程式碼區塊 */
    const char *fence = strstr(p, "```");
    while (fence != NULL) {
        const char *inner = ai_skip_markdown_fence(fence);
        parsed = cJSON_Parse(inner);
        if (parsed != NULL) {
            if (ai_has_valid_action(parsed)) return parsed;
            cJSON_Delete(parsed);
        }
        fence = strstr(fence + 3, "```");
    }

    /* 最後嘗試從大括號位置解析內嵌 JSON 決策物件 */
    const char *brace = strchr(p, '{');
    while (brace != NULL) {
        parsed = cJSON_Parse(brace);
        if (parsed != NULL) {
            if (ai_has_valid_action(parsed)) return parsed;
            cJSON_Delete(parsed);
        }
        brace = strchr(brace + 1, '{');
    }

    return NULL;
}

/* 遍歷 Gemini content.parts 陣列，略過 "thought": true 思考片段並擷取決策 JSON */
static cJSON* ai_extract_decision_from_parts(const cJSON *parts) {
    if (parts == NULL || !cJSON_IsArray(parts)) return NULL;

    int part_count = cJSON_GetArraySize(parts);
    for (int i = 0; i < part_count; i++) {
        cJSON *part = cJSON_GetArrayItem(parts, i);
        if (part == NULL || !cJSON_IsObject(part)) continue;

        /* 略過 Gemini include_thoughts=True 產生的推理過程片段 */
        cJSON *thought = cJSON_GetObjectItem(part, "thought");
        if (cJSON_IsTrue(thought)) {
            continue;
        }

        cJSON *text = cJSON_GetObjectItem(part, "text");
        if (text != NULL && cJSON_IsString(text)) {
            cJSON *candidate = ai_extract_decision_from_text(text->valuestring);
            if (candidate != NULL) {
                AI_LOG("[AI DEBUG] Extracted decision JSON from part[%d]\n", i);
                return candidate;
            }
        }
    }
    return NULL;
}

/* 從已解析的 JSON 節點（直接物件、單一包裝物件或陣列包裝）擷取決策物件 */
static cJSON* ai_extract_decision_from_node(const cJSON *node) {
    if (node == NULL) return NULL;

    if (cJSON_IsArray(node)) {
        /* 陣列包裝格式：遍歷所有元素尋找包含合法決策的物件 */
        int count = cJSON_GetArraySize(node);
        for (int i = 0; i < count; i++) {
            cJSON *item = cJSON_GetArrayItem(node, i);
            cJSON *found = ai_extract_decision_from_node(item);
            if (found != NULL) return found;
        }
        return NULL;
    }

    if (!cJSON_IsObject(node)) return NULL;

    /* 直接決策物件：{"action": "...", "card": ...} */
    if (ai_has_valid_action(node)) {
        return cJSON_Duplicate(node, 1);
    }

    /* 標準 ADK / Reasoning Engine 包裝：{"content": {"parts": [...]}} */
    cJSON *content = cJSON_GetObjectItem(node, "content");
    if (content != NULL && cJSON_IsObject(content)) {
        cJSON *parts = cJSON_GetObjectItem(content, "parts");
        cJSON *found = ai_extract_decision_from_parts(parts);
        if (found != NULL) return found;
    }

    /* 相容 Gemini GenerateContentResponse：{"candidates": [{"content": {"parts": [...]}}]} */
    cJSON *candidates = cJSON_GetObjectItem(node, "candidates");
    if (candidates != NULL && cJSON_IsArray(candidates)) {
        int cand_count = cJSON_GetArraySize(candidates);
        for (int i = 0; i < cand_count; i++) {
            cJSON *cand = cJSON_GetArrayItem(candidates, i);
            cJSON *found = ai_extract_decision_from_node(cand);
            if (found != NULL) return found;
        }
    }

    /* 相容 Vertex AI Reasoning Engine :query 包裝格式：{"output": ...} */
    cJSON *output = cJSON_GetObjectItem(node, "output");
    if (output != NULL) {
        if (cJSON_IsString(output)) {
            cJSON *found = ai_extract_decision_from_text(output->valuestring);
            if (found != NULL) return found;
        } else {
            cJSON *found = ai_extract_decision_from_node(output);
            if (found != NULL) return found;
        }
    }

    return NULL;
}

ai_decision_t ai_parse_decision(const char* json_response) {
    ai_decision_t decision = {AI_ACTION_NONE, 0, {0, 0}};
    if (json_response == NULL || json_response[0] == '\0') return decision;

    cJSON *target_root = NULL;
    const char *cursor = json_response;
    int parsed_any_json = 0;

    /* 依序掃描回應內容，支援單筆 JSON、包裝陣列與多事件 SSE (data: ...) 串流 */
    while (*cursor != '\0' && target_root == NULL) {
        while (*cursor && isspace((unsigned char)*cursor)) cursor++;
        if (*cursor == '\0') break;

        /* 去除 SSE 的 data: 前綴 */
        if (strncmp(cursor, "data:", 5) == 0) {
            cursor += 5;
            while (*cursor == ' ' || *cursor == '\t') cursor++;
        }

        const char *parse_start = ai_skip_markdown_fence(cursor);
        const char *parse_end = NULL;
        cJSON *resp_root = cJSON_ParseWithOpts(parse_start, &parse_end, 0);
        if (resp_root != NULL) {
            parsed_any_json = 1;
            target_root = ai_extract_decision_from_node(resp_root);
            cJSON_Delete(resp_root);
            if (target_root != NULL) break;

            if (parse_end != NULL && parse_end > cursor) {
                cursor = parse_end;
                continue;
            }
            break;
        }

        /* 若本行非 JSON（如 SSE event: / 註解行），跳至下一行繼續掃描 */
        const char *next_line = strchr(cursor, '\n');
        if (next_line == NULL) break;
        cursor = next_line + 1;
    }

    /* 備援：僅在回應整體無法解析為 JSON 結構時，嘗試從純文字中擷取內嵌決策 */
    if (target_root == NULL && !parsed_any_json) {
        target_root = ai_extract_decision_from_text(json_response);
    }

    if (target_root == NULL) {
        AI_LOG("[AI ERROR] Failed to parse valid decision JSON from response\n");
        return decision;
    }

    cJSON *action_item = cJSON_GetObjectItem(target_root, "action");
    if (action_item != NULL && cJSON_IsString(action_item)) {
        const char *act = action_item->valuestring;
        AI_LOG("[AI DEBUG] Parsed Action: %s\n", act);
        if (ai_str_ieq(act, "discard")) decision.action = AI_ACTION_DISCARD;
        else if (ai_str_ieq(act, "eat")) decision.action = AI_ACTION_EAT;
        else if (ai_str_ieq(act, "pong")) decision.action = AI_ACTION_PONG;
        else if (ai_str_ieq(act, "kang")) decision.action = AI_ACTION_KANG;
        else if (ai_str_ieq(act, "win")) decision.action = AI_ACTION_WIN;
        else decision.action = AI_ACTION_PASS;
    }

    cJSON *card_item = cJSON_GetObjectItem(target_root, "card");
    if (card_item != NULL && cJSON_IsNumber(card_item)) {
        decision.card = card_item->valueint;
    }

    cJSON *meld_cards = cJSON_GetObjectItem(target_root, "meld_cards");
    if (meld_cards != NULL && cJSON_IsArray(meld_cards)) {
        cJSON *mc1 = cJSON_GetArrayItem(meld_cards, 0);
        cJSON *mc2 = cJSON_GetArrayItem(meld_cards, 1);
        if (mc1 != NULL && cJSON_IsNumber(mc1)) decision.meld_cards[0] = mc1->valueint;
        if (mc2 != NULL && cJSON_IsNumber(mc2)) decision.meld_cards[1] = mc2->valueint;
    }

    cJSON_Delete(target_root);
    return decision;
}

cJSON* ai_serialize_request(const char* inner_json) {
    cJSON *wrapper = cJSON_CreateObject();
    if (wrapper == NULL) return NULL;

    const char *safe_inner = inner_json ? inner_json : "";

    if (is_reasoning_engine) {
        /* GCP Agent Engine 格式：{"input": {"user_id": "...", "session_id": "...", "message": "..."}, "class_method": "..."} */
        if (strstr(ai_endpoint, ":streamQuery") != NULL) {
            cJSON_AddStringToObject(wrapper, "class_method", "stream_query");
        } else {
            cJSON_AddStringToObject(wrapper, "class_method", "query");
        }

        cJSON *input_node = cJSON_CreateObject();
        cJSON_AddStringToObject(input_node, "user_id", (char*)my_name);
        if (ai_gcp_session_name[0] != '\0') {
            cJSON_AddStringToObject(input_node, "session_id", ai_gcp_session_name);
        }

        /* 將 inner_json 以原始字串傳送，避免後端驗證 Content 模型時出現欄位錯誤 */
        cJSON_AddStringToObject(input_node, "message", safe_inner);

        cJSON_AddItemToObject(wrapper, "input", input_node);
    } else {
        /* 本地 ADK 包裝格式 */
        cJSON_AddStringToObject(wrapper, "appName", "agent");
        cJSON_AddStringToObject(wrapper, "userId", (char*)my_name);
        cJSON_AddStringToObject(wrapper, "sessionId", ai_session_id);

        cJSON *newMessage = cJSON_CreateObject();
        cJSON_AddStringToObject(newMessage, "role", "user");

        cJSON *parts = cJSON_CreateArray();
        cJSON *part = cJSON_CreateObject();
        cJSON_AddStringToObject(part, "text", safe_inner);
        cJSON_AddItemToArray(parts, part);

        cJSON_AddItemToObject(newMessage, "parts", parts);
        cJSON_AddItemToObject(wrapper, "newMessage", newMessage);
    }

    return wrapper;
}

ai_decision_t ai_get_decision(ai_phase_t phase, int card, int from_seat) {
    ai_decision_t decision = {AI_ACTION_NONE, 0, {0, 0}};
    CURL *curl;
    CURLcode res;
    struct curl_slist *headers = NULL;
    struct memory chunk = {0};
    char *inner_json;
    cJSON *wrapper = NULL;
    char *final_payload = NULL;
    int retries = 0;
    const int max_retries = 3;

    if (!ai_enabled) return decision;

    inner_json = ai_serialize_state(phase, card, from_seat);
    if (inner_json == NULL) return decision;
    wrapper = ai_serialize_request(inner_json);
    if (wrapper == NULL) {
        free(inner_json);
        return decision;
    }
    final_payload = cJSON_PrintUnformatted(wrapper);
    if (final_payload == NULL) {
        cJSON_Delete(wrapper);
        free(inner_json);
        return decision;
    }
    
    AI_LOG("[AI DEBUG] Request Payload: %s\n", final_payload);

    // Send Request
    curl = curl_easy_init();
    if (curl) {
        char run_url[1024];
        if (is_reasoning_engine) {
            strncpy(run_url, ai_endpoint, sizeof(run_url) - 1);
            run_url[sizeof(run_url) - 1] = '\0';
        } else {
            snprintf(run_url, sizeof(run_url), "%s/run", ai_endpoint);
        }
        AI_LOG("[AI DEBUG] Sending Decision Request to: %s\n", run_url);

        headers = curl_slist_append(headers, "Content-Type: application/json");
        if (is_reasoning_engine && ai_auth_token[0]) {
            char auth_hdr[4200];
            snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", ai_auth_token);
            headers = curl_slist_append(headers, auth_hdr);
        }

        curl_easy_setopt(curl, CURLOPT_URL, run_url);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, final_payload);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, (void *)&chunk);
        ai_configure_tls(curl);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L); // 60s timeout per attempt

        show_ai_thinking();
        
        do {
            if (retries > 0) {
                 AI_LOG("[AI DEBUG] Retrying request (attempt %d/%d)...\n", retries + 1, max_retries);
                 // Clear previous response data
                 if (chunk.response) { free(chunk.response); chunk.response = NULL; chunk.size = 0; }
            }
            res = curl_easy_perform(curl);
            
            // Handle Token Expiration for Reasoning Engines
            if (res == CURLE_OK && is_reasoning_engine) {
                long response_code;
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);
                if (response_code == 401) {
                    AI_LOG("[AI DEBUG] Received 401. Refreshing token...\n");
                    ai_refresh_token();
                    
                    // Update headers with new token
                    if (headers) curl_slist_free_all(headers);
                    headers = NULL;
                    headers = curl_slist_append(headers, "Content-Type: application/json");
                    if (ai_auth_token[0]) {
                        char auth_hdr[4200];
                        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", ai_auth_token);
                        headers = curl_slist_append(headers, auth_hdr);
                    }
                    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
                    
                    // Reset chunk and retry immediately (counts as a retry)
                    if (chunk.response) { free(chunk.response); chunk.response = NULL; chunk.size = 0; }
                    res = curl_easy_perform(curl);
                }
            }

            if (res == CURLE_OK) break;
            retries++;
        } while (retries < max_retries);
        
        hide_ai_thinking();

        cJSON *resp_json = NULL;
        const char *err = NULL;

        if (res == CURLE_OK) {
            AI_LOG("[AI DEBUG] Request Successful. Response size: %zu\n", chunk.size);
            if (chunk.response) {
                resp_json = cJSON_Parse(chunk.response);
                if (!resp_json) {
                    resp_json = cJSON_CreateString(chunk.response);
                }
            }
            decision = ai_parse_decision(chunk.response);
        } else {
            AI_ERR("[AI ERROR] curl_easy_perform() failed after %d retries: %s\n", max_retries, curl_easy_strerror(res));
            err = curl_easy_strerror(res);
        }

        // New Fallback Logic: Disable AI on Error
        if (decision.action == AI_ACTION_NONE) {
            AI_ERR("[AI ERROR] Failed to get valid decision. Disabling AI.\n");
            display_comment("AI Error! Switching to Manual Mode.");
            ai_set_enabled(0);
        }

        /* 記錄決策追蹤日誌：展開字串化的遊戲狀態為 JSON 物件，方便檢視與查詢 */
        cJSON *log_wrapper = cJSON_Duplicate(wrapper, 1);
        if (log_wrapper != NULL) {
            cJSON *l_nm = cJSON_GetObjectItem(log_wrapper, "newMessage");
            if (l_nm != NULL) {
                cJSON *l_parts = cJSON_GetObjectItem(l_nm, "parts");
                if (l_parts != NULL && cJSON_GetArraySize(l_parts) > 0) {
                    cJSON *l_part0 = cJSON_GetArrayItem(l_parts, 0);
                    if (l_part0 != NULL) {
                        cJSON *parsed_inner = cJSON_Parse(inner_json);
                        if (parsed_inner != NULL) {
                            cJSON_ReplaceItemInObject(l_part0, "text", parsed_inner);
                        }
                    }
                }
            } else {
                /* Reasoning Engine 模式：展開 input.message 字串為結構化 JSON */
                cJSON *l_input = cJSON_GetObjectItem(log_wrapper, "input");
                if (l_input != NULL && cJSON_GetObjectItem(l_input, "message") != NULL) {
                    cJSON *parsed_inner = cJSON_Parse(inner_json);
                    if (parsed_inner != NULL) {
                        cJSON_ReplaceItemInObject(l_input, "message", parsed_inner);
                    }
                }
            }

            ai_send_log_to_server("decision", log_wrapper, resp_json, err);
            cJSON_Delete(log_wrapper);
        }

        if (resp_json) cJSON_Delete(resp_json);
        curl_easy_cleanup(curl);
        curl_slist_free_all(headers);
    }
    
    if (wrapper) cJSON_Delete(wrapper);
    free(inner_json);
    if (final_payload) free(final_payload);
    if (chunk.response) free(chunk.response);

    return decision;
}
