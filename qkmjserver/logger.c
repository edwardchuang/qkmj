#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "logger.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mongo.h"

#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#elif defined(HAVE_CJSON_H)
#include <cJSON.h>
#else
#include <cJSON.h>
#endif

static const char* kLevelStrings[] = {"DEBUG", "INFO", "WARN", "ERROR",
                                      "FATAL"};

/* 格式化目前本地時間字串（執行緒安全） */
static void format_current_time(time_t now, char* buf, size_t buf_size) {
  struct tm local_tm;
  if (localtime_r(&now, &local_tm) != NULL) {
    strftime(buf, buf_size, "%Y-%m-%d %H:%M:%S", &local_tm);
  } else {
    snprintf(buf, buf_size, "1970-01-01 00:00:00");
  }
}

/* 輸出結構化日誌至 stderr，並依等級寫入 MongoDB */
void log_message(LogLevel level, const char* file, int line, const char* fmt,
                 ...) {
  if (level < LOG_LEVEL_DEBUG || level > LOG_LEVEL_FATAL) {
    level = LOG_LEVEL_INFO;
  }

  /* 1. 格式化日誌訊息 */
  char message[2048];
  va_list args;
  va_start(args, fmt);
  vsnprintf(message, sizeof(message), fmt ? fmt : "", args);
  va_end(args);

  /* 2. 取得時間戳記 */
  time_t now = time(NULL);
  char time_buf[64];
  format_current_time(now, time_buf, sizeof(time_buf));

  /* 3. 擷取檔名 */
  const char* safe_file = file ? file : "unknown";
  const char* short_file = strrchr(safe_file, '/');
  if (short_file != NULL) {
    short_file++;
  } else {
    short_file = safe_file;
  }

  /* 4. 以 JSON 格式輸出至標準錯誤 (stderr) */
  cJSON* log_obj = cJSON_CreateObject();
  if (log_obj != NULL) {
    cJSON_AddStringToObject(log_obj, "timestamp", time_buf);
    cJSON_AddStringToObject(log_obj, "level", kLevelStrings[level]);
    cJSON_AddStringToObject(log_obj, "file", short_file);
    cJSON_AddNumberToObject(log_obj, "line", line);
    cJSON_AddStringToObject(log_obj, "message", message);

    char* json_str = cJSON_PrintUnformatted(log_obj);
    if (json_str != NULL) {
      fprintf(stderr, "%s\n", json_str);
      free(json_str);
    }
    cJSON_Delete(log_obj);
  }

  /* 5. 依環境變數 MONGO_LOG_LEVEL 決定是否寫入 MongoDB（預設 INFO） */
  const char* env_level_str = getenv("MONGO_LOG_LEVEL");
  LogLevel min_mongo_level = LOG_LEVEL_INFO;

  if (env_level_str != NULL) {
    if (strncmp(env_level_str, "DEBUG", 6) == 0) {
      min_mongo_level = LOG_LEVEL_DEBUG;
    } else if (strncmp(env_level_str, "INFO", 5) == 0) {
      min_mongo_level = LOG_LEVEL_INFO;
    } else if (strncmp(env_level_str, "WARN", 5) == 0) {
      min_mongo_level = LOG_LEVEL_WARN;
    } else if (strncmp(env_level_str, "ERROR", 6) == 0) {
      min_mongo_level = LOG_LEVEL_ERROR;
    } else if (strncmp(env_level_str, "FATAL", 6) == 0) {
      min_mongo_level = LOG_LEVEL_FATAL;
    }
  }

  if (level >= min_mongo_level) {
    bson_t* doc = BCON_NEW("timestamp", BCON_DATE_TIME((int64_t)now * 1000),
                           "level", BCON_UTF8(kLevelStrings[level]), "file",
                           BCON_UTF8(short_file), "line", BCON_INT32(line),
                           "message", BCON_UTF8(message));
    if (doc != NULL) {
      mongo_insert_document(MONGO_DB_NAME, MONGO_COLLECTION_LOGS, doc);
      bson_destroy(doc);
    }
  }
}

/* 記錄對局 JSON 資料至 stderr 與 MongoDB */
void log_game_record(const char* json_str) {
  if (json_str == NULL) {
    return;
  }

  time_t now = time(NULL);
  char time_buf[64];
  format_current_time(now, time_buf, sizeof(time_buf));

  fprintf(stderr, "[%s] [GAME] %s\n", time_buf, json_str);

  bson_error_t error;
  bson_t* data_bson =
      bson_new_from_json((const uint8_t*)json_str, -1, &error);

  if (data_bson != NULL) {
    bson_t* doc = bson_new();
    BSON_APPEND_UTF8(doc, "level", "game_record");
    BSON_APPEND_DATE_TIME(doc, "timestamp", (int64_t)now * 1000);
    BSON_APPEND_DOCUMENT(doc, "data", data_bson);

    /* 僅在 match_id 為有效 UTF-8 字串時提取至頂層欄位，避免型別錯誤導致崩潰 */
    bson_iter_t iter;
    if (bson_iter_init_find(&iter, data_bson, "match_id") &&
        BSON_ITER_HOLDS_UTF8(&iter)) {
      const char* match_id = bson_iter_utf8(&iter, NULL);
      if (match_id != NULL) {
        BSON_APPEND_UTF8(doc, "match_id", match_id);
      }
    }

    mongo_insert_document(MONGO_DB_NAME, MONGO_COLLECTION_LOGS, doc);
    bson_destroy(doc);
    bson_destroy(data_bson);
  } else {
    /* 若非合法 JSON，退回純文字格式寫入 */
    bson_t* doc = BCON_NEW("level", BCON_UTF8("game_record"), "message",
                           BCON_UTF8(json_str), "timestamp",
                           BCON_DATE_TIME((int64_t)now * 1000));
    if (doc != NULL) {
      mongo_insert_document(MONGO_DB_NAME, MONGO_COLLECTION_LOGS, doc);
      bson_destroy(doc);
    }
  }
}
