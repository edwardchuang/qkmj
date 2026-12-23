#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <ctype.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* 跨平台引入 cJSON 標頭檔 */
#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif
#include <mongoc/mongoc.h>

#include "mongo.h"

/* 終端機輸出顏色代碼 */
#define CLR_RESET   "\x1b[0m"
#define CLR_HEADER  "\x1b[1;34m"
#define CLR_PROMPT  "\x1b[1;32m"
#define CLR_INFO    "\x1b[1;36m"
#define CLR_SUCCESS "\x1b[1;32m"
#define CLR_WARN    "\x1b[1;33m"
#define CLR_ERROR   "\x1b[1;31m"
#define CLR_JSON    "\x1b[0;37m"

static int debug_enabled = 0;

/* 將 long long 安全夾限至 int 範圍，避免轉換溢位 */
static int clamp_ll_to_int(long long val) {
  if (val > (long long)INT_MAX) {
    return INT_MAX;
  }
  if (val < (long long)INT_MIN) {
    return INT_MIN;
  }
  return (int)val;
}

/* 將 double 安全夾限至 int 範圍，並排除 NaN */
static int clamp_double_to_int(double val) {
  if (val != val) { /* 排除 NaN */
    return 0;
  }
  if (val >= (double)INT_MAX) {
    return INT_MAX;
  }
  if (val <= (double)INT_MIN) {
    return INT_MIN;
  }
  return (int)val;
}

/* 麻將牌號對應中文名稱 */
static const char* get_card_name(int card) {
  static char buf[32];
  static const char* zh_num[] = {"零", "一", "二", "三", "四",
                                 "五", "六", "七", "八", "九"};
  static const char* flower_names[] = {"春１", "夏２", "秋３", "冬４",
                                       "梅１", "蘭２", "菊３", "竹４"};

  switch (card) {
    case 0:
      return "??";
    case 10:
      return "摸牌";
    case 20:
      return "＊＊";
    case 30:
      return "東";
    case 40:
      return "南";
    case 50:
      return "西";
    case 60:
      return "北";
    case 31:
      return "東風";
    case 32:
      return "南風";
    case 33:
      return "西風";
    case 34:
      return "北風";
    case 41:
      return "紅中";
    case 42:
      return "白板";
    case 43:
      return "青發";
    default:
      break;
  }
  if (card >= 1 && card <= 9) {
    snprintf(buf, sizeof(buf), "%s萬", zh_num[card]);
    return buf;
  }
  if (card >= 11 && card <= 19) {
    snprintf(buf, sizeof(buf), "%s索", zh_num[card - 10]);
    return buf;
  }
  if (card >= 21 && card <= 29) {
    snprintf(buf, sizeof(buf), "%s筒", zh_num[card - 20]);
    return buf;
  }
  if (card >= 51 && card <= 58) {
    return flower_names[card - 51];
  }
  snprintf(buf, sizeof(buf), "%d", card);
  return buf;
}

/* 連線至 MongoDB 並取得 logs 集合 */
static mongoc_collection_t* get_logs_collection(mongoc_client_t** client_out) {
  const char* uri_str = getenv("MONGO_URI");
  if (!uri_str) {
    uri_str = "mongodb://localhost:27017";
  }

  mongoc_client_t* client = mongoc_client_new(uri_str);
  if (!client) {
    return NULL;
  }

  *client_out = client;
  return mongoc_client_get_collection(client, MONGO_DB_NAME,
                                      MONGO_COLLECTION_LOGS);
}

/* 將 cJSON 物件轉換為 BSON 文件 */
static bson_t* cjson_to_bson(cJSON* json) {
  char* str = cJSON_PrintUnformatted(json);
  if (!str) {
    return NULL;
  }
  bson_error_t error;
  bson_t* bson = bson_new_from_json((const uint8_t*)str, -1, &error);
  if (!bson) {
    fprintf(stderr, "%sBSON Error: %s%s\n", CLR_ERROR, error.message,
            CLR_RESET);
  }
  free(str);
  return bson;
}

/* 檢查物件是否僅包含單一 Extended JSON 數值鍵，並原地轉為標準 cJSON_Number */
static bool try_unwrap_extended_number(cJSON* obj) {
  cJSON* num_int = cJSON_GetObjectItem(obj, "$numberInt");
  if (num_int && cJSON_IsString(num_int) && num_int->valuestring != NULL &&
      obj->child == num_int && num_int->next == NULL) {
    long long val = strtoll(num_int->valuestring, NULL, 10);
    cJSON* tmp = cJSON_DetachItemFromObject(obj, "$numberInt");
    cJSON_Delete(tmp);

    obj->type = cJSON_Number;
    obj->valueint = clamp_ll_to_int(val);
    obj->valuedouble = (double)val;
    return true;
  }

  cJSON* num_long = cJSON_GetObjectItem(obj, "$numberLong");
  if (num_long && cJSON_IsString(num_long) && num_long->valuestring != NULL &&
      obj->child == num_long && num_long->next == NULL) {
    long long val = strtoll(num_long->valuestring, NULL, 10);
    cJSON* tmp = cJSON_DetachItemFromObject(obj, "$numberLong");
    cJSON_Delete(tmp);

    obj->type = cJSON_Number;
    obj->valueint = clamp_ll_to_int(val);
    obj->valuedouble = (double)val;
    return true;
  }

  cJSON* num_double = cJSON_GetObjectItem(obj, "$numberDouble");
  if (num_double && cJSON_IsString(num_double) &&
      num_double->valuestring != NULL && obj->child == num_double &&
      num_double->next == NULL) {
    double val = strtod(num_double->valuestring, NULL);
    cJSON* tmp = cJSON_DetachItemFromObject(obj, "$numberDouble");
    cJSON_Delete(tmp);

    obj->type = cJSON_Number;
    obj->valueint = clamp_double_to_int(val);
    obj->valuedouble = val;
    return true;
  }

  return false;
}

/* 遞迴將 MongoDB Canonical Extended JSON 數值包裝轉回標準 JSON 數字 */
void sanitize_mongo_json(cJSON* item) {
  cJSON* curr = item;
  while (curr) {
    if (cJSON_IsObject(curr)) {
      if (!try_unwrap_extended_number(curr)) {
        sanitize_mongo_json(curr->child);
      }
    } else if (cJSON_IsArray(curr)) {
      sanitize_mongo_json(curr->child);
    }
    curr = curr->next;
  }
}

/* 列出最近 20 場對局清單 */
void kifu_list(void) {
  mongoc_client_t* client = NULL;
  bson_error_t error;
  mongoc_collection_t* collection = get_logs_collection(&client);
  if (!collection) {
    printf("%sFailed to connect to MongoDB.%s\n", CLR_ERROR, CLR_RESET);
    return;
  }

  cJSON* pipe = cJSON_CreateArray();
  cJSON* match = cJSON_CreateObject();
  cJSON* match_q = cJSON_CreateObject();
  cJSON_AddStringToObject(match_q, "level", "game_trace");

  /* 過濾診斷日誌，避免計入實際手數 */
  cJSON* action_filter = cJSON_CreateObject();
  cJSON* nin_list = cJSON_CreateArray();
  cJSON_AddItemToArray(nin_list, cJSON_CreateString("DEADLOCK_DIAG"));
  cJSON_AddItemToArray(nin_list, cJSON_CreateString("CLIENT_STALL_DIAG"));
  cJSON_AddItemToObject(action_filter, "$nin", nin_list);
  cJSON_AddItemToObject(match_q, "action", action_filter);

  cJSON_AddItemToObject(match, "$match", match_q);
  cJSON_AddItemToArray(pipe, match);

  cJSON* group = cJSON_CreateObject();
  cJSON* group_q = cJSON_CreateObject();
  cJSON_AddStringToObject(group_q, "_id", "$match_id");
  cJSON* st = cJSON_CreateObject();
  cJSON_AddStringToObject(st, "$min", "$timestamp");
  cJSON_AddItemToObject(group_q, "start_time", st);
  cJSON* mv = cJSON_CreateObject();
  cJSON_AddNumberToObject(mv, "$sum", 1);
  cJSON_AddItemToObject(group_q, "moves", mv);
  cJSON* pl = cJSON_CreateObject();
  cJSON_AddStringToObject(pl, "$addToSet", "$user_id");
  cJSON_AddItemToObject(group_q, "players", pl);
  cJSON_AddItemToObject(group, "$group", group_q);
  cJSON_AddItemToArray(pipe, group);

  cJSON* sort = cJSON_CreateObject();
  cJSON* sort_q = cJSON_CreateObject();
  cJSON_AddNumberToObject(sort_q, "start_time", -1);
  cJSON_AddItemToObject(sort, "$sort", sort_q);
  cJSON_AddItemToArray(pipe, sort);

  cJSON* limit = cJSON_CreateObject();
  cJSON_AddNumberToObject(limit, "$limit", 20);
  cJSON_AddItemToArray(pipe, limit);

  bson_t* bson_pipe = cjson_to_bson(pipe);
  cJSON_Delete(pipe);
  if (!bson_pipe) {
    mongoc_collection_destroy(collection);
    mongoc_client_destroy(client);
    return;
  }

  mongoc_cursor_t* cursor = mongoc_collection_aggregate(
      collection, MONGOC_QUERY_NONE, bson_pipe, NULL, NULL);
  const bson_t* doc = NULL;

  printf("\n%s%-20s | %-20s | %-6s | %s%s\n", CLR_HEADER, "Match ID",
         "Start Time", "Moves", "Players", CLR_RESET);
  printf(
      "------------------------------------------------------------------------"
      "--------\n");

  while (mongoc_cursor_next(cursor, &doc)) {
    bson_iter_t iter;
    const char* mid = "unknown";
    int64_t ts = 0;
    int64_t moves = 0;

    if (bson_iter_init_find(&iter, doc, "_id") && BSON_ITER_HOLDS_UTF8(&iter)) {
      const char* val = bson_iter_utf8(&iter, NULL);
      if (val) mid = val;
    }
    if (bson_iter_init_find(&iter, doc, "start_time")) {
      ts = bson_iter_as_int64(&iter);
    }
    if (bson_iter_init_find(&iter, doc, "moves")) {
      moves = bson_iter_as_int64(&iter);
    }

    /* 使用執行緒安全的 localtime_r 轉換時間格式 */
    time_t t = (time_t)(ts / 1000);
    char time_buf[32] = "unknown";
    struct tm tm_buf;
    if (localtime_r(&t, &tm_buf) != NULL) {
      strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", &tm_buf);
    }

    printf("%s | %s | %-6lld | ", mid, time_buf, (long long)moves);

    if (bson_iter_init_find(&iter, doc, "players") &&
        BSON_ITER_HOLDS_ARRAY(&iter)) {
      const uint8_t* data = NULL;
      uint32_t len = 0;
      bson_iter_array(&iter, &len, &data);
      bson_t* players_bson = bson_new_from_data(data, len);
      if (players_bson) {
        bson_iter_t p_iter;
        int first = 1;
        if (bson_iter_init(&p_iter, players_bson)) {
          while (bson_iter_next(&p_iter)) {
            if (!BSON_ITER_HOLDS_UTF8(&p_iter)) {
              continue;
            }
            const char* p_name = bson_iter_utf8(&p_iter, NULL);
            if (!p_name) {
              continue;
            }
            if (!first) {
              printf(", ");
            }
            printf("%s", p_name);
            first = 0;
          }
        }
        bson_destroy(players_bson);
      }
    }
    printf("\n");
  }

  if (mongoc_cursor_error(cursor, &error)) {
    printf("%sCursor Error: %s%s\n", CLR_ERROR, error.message, CLR_RESET);
  }

  mongoc_cursor_destroy(cursor);
  bson_destroy(bson_pipe);
  mongoc_collection_destroy(collection);
  mongoc_client_destroy(client);
}

/* 匯出指定對局（或單一手數）供 AI 除錯使用之標準 JSON 狀態 */
void kifu_dump(const char* match_id, int target_serial) {
  mongoc_client_t* client = NULL;
  mongoc_collection_t* collection = get_logs_collection(&client);
  if (!collection) {
    printf("%sFailed to connect to MongoDB.%s\n", CLR_ERROR, CLR_RESET);
    return;
  }

  cJSON* filter = cJSON_CreateObject();
  cJSON_AddStringToObject(filter, "match_id", match_id);
  cJSON_AddStringToObject(filter, "level", "game_trace");

  /* 診斷日誌也會佔用 move_serial，故需抓回所有紀錄並手動計算邏輯手數 */
  cJSON* opts = cJSON_CreateObject();
  cJSON* sort = cJSON_CreateObject();
  cJSON_AddNumberToObject(sort, "move_serial", 1);
  cJSON_AddItemToObject(opts, "sort", sort);

  bson_t* b_filter = cjson_to_bson(filter);
  bson_t* b_opts = cjson_to_bson(opts);
  cJSON_Delete(filter);
  cJSON_Delete(opts);

  if (!b_filter || !b_opts) {
    if (b_filter) bson_destroy(b_filter);
    if (b_opts) bson_destroy(b_opts);
    mongoc_collection_destroy(collection);
    mongoc_client_destroy(client);
    return;
  }

  mongoc_cursor_t* cursor =
      mongoc_collection_find_with_opts(collection, b_filter, b_opts, NULL);
  const bson_t* doc = NULL;
  int found = 0;
  int logical_serial = 0;

  while (mongoc_cursor_next(cursor, &doc)) {
    bson_iter_t iter;
    const char* action = "";

    if (bson_iter_init_find(&iter, doc, "action") &&
        BSON_ITER_HOLDS_UTF8(&iter)) {
      const char* val = bson_iter_utf8(&iter, NULL);
      if (val) action = val;
    }

    /* 跳過診斷日誌，確保與 list/show 的手數一致 */
    if (strcmp(action, "DEADLOCK_DIAG") == 0 ||
        strcmp(action, "CLIENT_STALL_DIAG") == 0) {
      continue;
    }

    logical_serial++;

    if (target_serial > 0 && logical_serial != target_serial) {
      continue;
    }

    if (bson_iter_init_find(&iter, doc, "state") &&
        BSON_ITER_HOLDS_DOCUMENT(&iter)) {
      const uint8_t* data = NULL;
      uint32_t len = 0;
      bson_iter_document(&iter, &len, &data);
      bson_t* state_bson = bson_new_from_data(data, len);
      if (state_bson) {
        char* json_extended = bson_as_canonical_extended_json(state_bson, NULL);
        if (json_extended) {
          /* 將 Extended JSON 轉為標準 JSON 輸出 */
          cJSON* root = cJSON_Parse(json_extended);
          if (root) {
            sanitize_mongo_json(root);
            char* json_standard = cJSON_PrintUnformatted(root);
            if (json_standard) {
              printf("%s\n", json_standard);
              free(json_standard);
              found++;
            }
            cJSON_Delete(root);
          } else {
            printf("%s\n", json_extended);
            found++;
          }
          bson_free(json_extended);
        }
        bson_destroy(state_bson);
      }
    }

    if (target_serial > 0) {
      break;
    }
  }

  if (target_serial > 0 && found == 0) {
    fprintf(stderr, "%sMove #%d not found in match %s%s\n", CLR_ERROR,
            target_serial, match_id, CLR_RESET);
  }

  mongoc_cursor_destroy(cursor);
  bson_destroy(b_filter);
  bson_destroy(b_opts);
  mongoc_collection_destroy(collection);
  mongoc_client_destroy(client);
}

/* 解析並印出單局結算紀錄 (game_record) */
static void print_game_record(const bson_t* doc) {
  printf("\n%s--- Round Result ---%s\n", CLR_SUCCESS, CLR_RESET);
  char* json = bson_as_canonical_extended_json(doc, NULL);
  if (!json) {
    return;
  }

  cJSON* res = cJSON_Parse(json);
  if (res) {
    /* 將 MongoDB Extended JSON ($numberInt/$numberLong/$numberDouble) 轉回標準數字 */
    sanitize_mongo_json(res);

    cJSON* data_obj = cJSON_GetObjectItem(res, "data");
    if (!cJSON_IsObject(data_obj)) {
      data_obj = res;
    }

    /* 優先讀取新版 "winner" 欄位，向下相容舊紀錄之 "winer" 欄位 */
    const char* winner =
        cJSON_GetStringValue(cJSON_GetObjectItem(data_obj, "winner"));
    if (!winner) {
      winner = cJSON_GetStringValue(cJSON_GetObjectItem(data_obj, "winer"));
    }
    const char* loser =
        cJSON_GetStringValue(cJSON_GetObjectItem(data_obj, "card_owner"));
    bool is_draw = false;

    if (cJSON_IsTrue(cJSON_GetObjectItem(data_obj, "is_draw"))) {
      is_draw = true;
    }
    if (winner && winner[0] == '\0') {
      is_draw = true;
    }

    if (is_draw) {
      printf("%sResult: Draw (Liu-Ju 流局)%s\n", CLR_WARN, CLR_RESET);
    } else if (winner) {
      if (loser && strcmp(winner, loser) == 0) {
        printf("%sWinner: %s (Self-Drawn 自摸)%s\n", CLR_SUCCESS, winner,
               CLR_RESET);
      } else {
        printf("%sWinner: %s%s | %sLoser: %s (Discarder 放槍)%s\n", CLR_SUCCESS,
               winner, CLR_RESET, CLR_ERROR, loser ? loser : "Unknown",
               CLR_RESET);
      }
    }

    const char* tais =
        cJSON_GetStringValue(cJSON_GetObjectItem(data_obj, "tais"));
    if (tais) {
      printf("Tai: %s\n", tais);
    }

    cJSON* base_item = cJSON_GetObjectItem(data_obj, "base_value");
    cJSON* tai_item = cJSON_GetObjectItem(data_obj, "tai_value");
    int base = cJSON_IsNumber(base_item) ? base_item->valueint : 0;
    int tai_val = cJSON_IsNumber(tai_item) ? tai_item->valueint : 0;
    printf("Config: Base=%d, Tai=%d\n", base, tai_val);

    cJSON* moneys = cJSON_GetObjectItem(data_obj, "moneys");
    if (cJSON_IsArray(moneys)) {
      printf("Money Changes:\n");
      int sz = cJSON_GetArraySize(moneys);
      for (int i = 0; i < sz; i++) {
        cJSON* m = cJSON_GetArrayItem(moneys, i);
        if (!cJSON_IsObject(m)) {
          continue;
        }
        const char* name = cJSON_GetStringValue(cJSON_GetObjectItem(m, "name"));
        cJSON* change_item = cJSON_GetObjectItem(m, "change_money");
        int change = cJSON_IsNumber(change_item) ? change_item->valueint : 0;
        printf("  %-10s : %s%d%s\n", name ? name : "Unknown",
               (change >= 0 ? CLR_SUCCESS : CLR_ERROR), change, CLR_RESET);
      }
    }
    cJSON_Delete(res);
  }
  bson_free(json);
}

/* 顯示指定對局的每手出牌歷程與最終結算結果 */
void kifu_show(const char* match_id) {
  mongoc_client_t* client = NULL;
  mongoc_collection_t* collection = get_logs_collection(&client);
  if (!collection) {
    printf("%sFailed to connect to MongoDB.%s\n", CLR_ERROR, CLR_RESET);
    return;
  }

  cJSON* filter = cJSON_CreateObject();
  cJSON_AddStringToObject(filter, "match_id", match_id);

  cJSON* opts = cJSON_CreateObject();
  cJSON* sort = cJSON_CreateObject();
  cJSON_AddNumberToObject(sort, "_id", 1);
  cJSON_AddItemToObject(opts, "sort", sort);

  bson_t* b_filter = cjson_to_bson(filter);
  bson_t* b_opts = cjson_to_bson(opts);
  cJSON_Delete(filter);
  cJSON_Delete(opts);

  if (!b_filter || !b_opts) {
    if (b_filter) bson_destroy(b_filter);
    if (b_opts) bson_destroy(b_opts);
    mongoc_collection_destroy(collection);
    mongoc_client_destroy(client);
    return;
  }

  mongoc_cursor_t* cursor =
      mongoc_collection_find_with_opts(collection, b_filter, b_opts, NULL);
  const bson_t* doc = NULL;

  printf("\n%s--- Match Record: %s ---%s\n", CLR_HEADER, match_id, CLR_RESET);

  int count = 0;
  int last_wind = -1;
  int last_dealer = -1;

  while (mongoc_cursor_next(cursor, &doc)) {
    bson_iter_t iter;
    const char* level = "";

    if (bson_iter_init_find(&iter, doc, "level") &&
        BSON_ITER_HOLDS_UTF8(&iter)) {
      const char* val = bson_iter_utf8(&iter, NULL);
      if (val) level = val;
    }

    if (strcmp(level, "game_record") == 0) {
      print_game_record(doc);
      continue;
    }

    if (strcmp(level, "game_trace") != 0) {
      continue;
    }

    const char* user = "Unknown";
    const char* action = "None";
    int card = 0;
    bool is_ai = false;
    int wind = -1;
    int dealer = -1;
    int serial = count + 1;

    bson_iter_t sub_iter;
    if (bson_iter_init_find(&iter, doc, "user_id") &&
        BSON_ITER_HOLDS_UTF8(&iter)) {
      const char* val = bson_iter_utf8(&iter, NULL);
      if (val) user = val;
    }
    if (bson_iter_init_find(&iter, doc, "action") &&
        BSON_ITER_HOLDS_UTF8(&iter)) {
      const char* val = bson_iter_utf8(&iter, NULL);
      if (val) action = val;
    }
    if (bson_iter_init_find(&iter, doc, "card") &&
        (BSON_ITER_HOLDS_INT32(&iter) || BSON_ITER_HOLDS_INT64(&iter))) {
      card = (int)bson_iter_as_int64(&iter);
    }
    if (bson_iter_init_find(&iter, doc, "is_ai") &&
        BSON_ITER_HOLDS_BOOL(&iter)) {
      is_ai = bson_iter_bool(&iter);
    }

    bson_iter_init(&iter, doc);
    if (bson_iter_find_descendant(&iter, "state.context.round_wind",
                                  &sub_iter) &&
        (BSON_ITER_HOLDS_INT32(&sub_iter) ||
         BSON_ITER_HOLDS_INT64(&sub_iter))) {
      wind = (int)bson_iter_as_int64(&sub_iter);
    }

    bson_iter_init(&iter, doc);
    if (bson_iter_find_descendant(&iter, "state.context.dealer", &sub_iter) &&
        (BSON_ITER_HOLDS_INT32(&sub_iter) ||
         BSON_ITER_HOLDS_INT64(&sub_iter))) {
      dealer = (int)bson_iter_as_int64(&sub_iter);
    }

    if (wind != last_wind || dealer != last_dealer) {
      static const char* wind_names[] = {"?", "東", "南", "西", "北"};
      printf("\n%s----------------------------------------%s\n", CLR_INFO,
             CLR_RESET);
      printf("%s>>> Round: %s風 %s家開莊 <<<%s\n", CLR_INFO,
             (wind >= 1 && wind <= 4) ? wind_names[wind] : "?",
             (dealer >= 1 && dealer <= 4) ? wind_names[dealer] : "?",
             CLR_RESET);
      last_wind = wind;
      last_dealer = dealer;
    }

    bool is_diag = (strcmp(action, "DEADLOCK_DIAG") == 0 ||
                    strcmp(action, "CLIENT_STALL_DIAG") == 0);
    if (is_diag && !debug_enabled) {
      continue;
    }

    const char* act_color = "";
    const char* act_reset = "";
    if (strcmp(action, "Win") == 0) {
      act_color = CLR_SUCCESS;
      act_reset = CLR_RESET;
    }

    printf("#%-3d %-10s %-4s | %s%-8s%s | %-4s", serial, user,
           is_ai ? "[AI]" : "", act_color, action, act_reset,
           get_card_name(card));

    if ((strcmp(action, "Pass") == 0 || is_diag) &&
        bson_iter_init_find(&iter, doc, "extra") &&
        BSON_ITER_HOLDS_DOCUMENT(&iter)) {
      const uint8_t* data = NULL;
      uint32_t len = 0;
      bson_iter_document(&iter, &len, &data);
      bson_t* extra = bson_new_from_data(data, len);
      if (extra) {
        if (is_diag) {
          printf("\n      %s[DIAG] %s", CLR_WARN, CLR_RESET);
          char* diag_json = bson_as_canonical_extended_json(extra, NULL);
          if (diag_json) {
            printf("%s%s", diag_json, CLR_RESET);
            bson_free(diag_json);
          }
        } else {
          bson_iter_t e_iter;
          printf(" (Passed: ");
          int first = 1;
          if (bson_iter_init(&e_iter, extra)) {
            while (bson_iter_next(&e_iter)) {
              if (BSON_ITER_HOLDS_BOOL(&e_iter) && bson_iter_bool(&e_iter)) {
                if (!first) {
                  printf(", ");
                }
                printf("%s", bson_iter_key(&e_iter));
                first = 0;
              }
            }
          }
          printf(")");
        }
        bson_destroy(extra);
      }
    }
    printf("\n");
    count++;
  }

  mongoc_cursor_destroy(cursor);
  bson_destroy(b_filter);
  bson_destroy(b_opts);

  if (count == 0) {
    printf("%sNo logs found for this Match ID.%s\n", CLR_WARN, CLR_RESET);
  }

  mongoc_collection_destroy(collection);
  mongoc_client_destroy(client);
}

/* 顯示命令說明 */
void print_help(void) {
  printf("%sKifu Tool Commands:%s\n", CLR_HEADER, CLR_RESET);
  printf("  %slist%s            : List 20 most recent matches\n", CLR_INFO,
         CLR_RESET);
  printf("  %sshow <id>%s       : Show move history and final result\n",
         CLR_INFO, CLR_RESET);
  printf(
      "  %sdump <id> [mv]%s  : Dump AI-ready JSON for all moves or specific "
      "move #\n",
      CLR_INFO, CLR_RESET);
  printf("  %sdebug <on|off>%s  : Toggle diagnostic logs (DEADLOCK/STALL)\n",
         CLR_INFO, CLR_RESET);
  printf("  %shelp%s            : Show this message\n", CLR_INFO, CLR_RESET);
  printf("  %sexit%s            : Exit tool\n", CLR_INFO, CLR_RESET);
}

int main(void) {
  char line[1024];

  printf("%s==========================================%s\n", CLR_HEADER,
         CLR_RESET);
  printf("%s           QKMJ KIFU BROWSER              %s\n", CLR_HEADER,
         CLR_RESET);
  printf("%s==========================================%s\n", CLR_HEADER,
         CLR_RESET);

  mongoc_init();

  while (1) {
    printf("%skifu> %s", CLR_PROMPT, CLR_RESET);
    if (!fgets(line, sizeof(line), stdin)) {
      break;
    }
    line[strcspn(line, "\r\n")] = '\0';
    if (line[0] == '\0') {
      continue;
    }

    if (strncmp(line, "list", 4) == 0) {
      kifu_list();
    } else if (strncmp(line, "show ", 5) == 0) {
      char* id = line + 5;
      while (*id && isspace((unsigned char)*id)) {
        id++;
      }
      if (*id != '\0') {
        kifu_show(id);
      } else {
        printf("%sUsage: show <match_id>%s\n", CLR_WARN, CLR_RESET);
      }
    } else if (strncmp(line, "dump ", 5) == 0) {
      char* args = line + 5;
      char* id = strtok(args, " ");
      char* mv = strtok(NULL, " ");
      if (id) {
        kifu_dump(id, mv ? atoi(mv) : 0);
      } else {
        printf("%sUsage: dump <match_id> [move_serial]%s\n", CLR_WARN,
               CLR_RESET);
      }
    } else if (strncmp(line, "debug ", 6) == 0) {
      if (strstr(line, "on")) {
        debug_enabled = 1;
        printf("%sDebug mode ENABLED (showing diagnostic logs).%s\n",
               CLR_SUCCESS, CLR_RESET);
      } else {
        debug_enabled = 0;
        printf("%sDebug mode DISABLED (hiding diagnostic logs).%s\n", CLR_WARN,
               CLR_RESET);
      }
    } else if (strncmp(line, "help", 4) == 0) {
      print_help();
    } else if (strncmp(line, "exit", 4) == 0 || strncmp(line, "quit", 4) == 0) {
      break;
    } else {
      printf("%sUnknown command. Type 'help'.%s\n", CLR_WARN, CLR_RESET);
    }
  }

  mongoc_cleanup();
  return 0;
}
