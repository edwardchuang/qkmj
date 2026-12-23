/*
 * 線上玩家工作階段管理員實作（以 MongoDB active_sessions 集合追蹤狀態）
 */
#include "session_manager.h"

#include <bson/bson.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#include "logger.h"
#include "mongo.h"

#define COL_SESSIONS "active_sessions"

bool session_mgmt_init(void) {
  /* 目前依賴全域 MongoDB 連線，保留索引初始化擴充點 */
  return true;
}

void session_mgmt_cleanup(void) {
  /* 連線生命週期由全域 mongo_disconnect() 統一管理 */
}

bool session_create(const char* username, const char* server_id,
                    const char* ip, long money) {
  if (username == NULL || username[0] == '\0' || server_id == NULL ||
      server_id[0] == '\0') {
    return false;
  }

  int64_t now_ms = (int64_t)time(NULL) * 1000;
  bson_t* doc = bson_new();
  BSON_APPEND_UTF8(doc, "username", username);
  BSON_APPEND_UTF8(doc, "server_id", server_id);
  BSON_APPEND_UTF8(doc, "ip", ip != NULL ? ip : "");
  BSON_APPEND_INT64(doc, "money", (int64_t)money);
  BSON_APPEND_DATE_TIME(doc, "login_time", now_ms);
  BSON_APPEND_DATE_TIME(doc, "last_active", now_ms);
  BSON_APPEND_UTF8(doc, "status", SESSION_STATUS_LOBBY);

  /* 以 username 為鍵值執行 Upsert，確保每位玩家僅保留單一有效工作階段 */
  bson_t* query = BCON_NEW("username", BCON_UTF8(username));
  bool success =
      mongo_replace_document(MONGO_DB_NAME, COL_SESSIONS, query, doc);

  bson_destroy(query);
  bson_destroy(doc);

  if (success) {
    LOG_INFO("Session created for user: %s (server_id: %s)", username,
             server_id);
  } else {
    LOG_ERROR("Failed to create session for user: %s", username);
  }

  return success;
}

bool session_destroy(const char* username) {
  if (username == NULL || username[0] == '\0') {
    return false;
  }

  bson_t* query = BCON_NEW("username", BCON_UTF8(username));
  bool success = mongo_delete_document(MONGO_DB_NAME, COL_SESSIONS, query);
  bson_destroy(query);

  if (success) {
    LOG_INFO("Session destroyed for user: %s", username);
  }

  return success;
}

bool session_destroy_by_server(const char* server_id) {
  if (server_id == NULL || server_id[0] == '\0') {
    return false;
  }

  bson_t* query = BCON_NEW("server_id", BCON_UTF8(server_id));
  bool success = mongo_delete_many(MONGO_DB_NAME, COL_SESSIONS, query);
  bson_destroy(query);

  if (success) {
    LOG_INFO("Sessions destroyed for server: %s", server_id);
  } else {
    LOG_ERROR("Failed to destroy sessions for server: %s", server_id);
  }

  return success;
}

bool session_heartbeat(const char* username) {
  if (username == NULL || username[0] == '\0') {
    return false;
  }

  int64_t now_ms = (int64_t)time(NULL) * 1000;
  bson_t* query = BCON_NEW("username", BCON_UTF8(username));
  bson_t* update =
      BCON_NEW("$set", "{", "last_active", BCON_DATE_TIME(now_ms), "}");

  bool success =
      mongo_update_document(MONGO_DB_NAME, COL_SESSIONS, query, update);

  bson_destroy(query);
  bson_destroy(update);

  return success;
}

bool session_update_status(const char* username, const char* status,
                           const char* table_leader) {
  if (username == NULL || username[0] == '\0' || status == NULL ||
      status[0] == '\0') {
    return false;
  }

  int64_t now_ms = (int64_t)time(NULL) * 1000;
  bson_t* query = BCON_NEW("username", BCON_UTF8(username));
  bson_t* update;

  if (table_leader != NULL) {
    update = BCON_NEW("$set", "{", "status", BCON_UTF8(status), "current_table",
                      BCON_UTF8(table_leader), "last_active",
                      BCON_DATE_TIME(now_ms), "}");
  } else {
    update = BCON_NEW("$set", "{", "status", BCON_UTF8(status), "current_table",
                      BCON_NULL, "last_active", BCON_DATE_TIME(now_ms), "}");
  }

  bool success =
      mongo_update_document(MONGO_DB_NAME, COL_SESSIONS, query, update);

  bson_destroy(query);
  bson_destroy(update);

  return success;
}

bool session_is_online(const char* username) {
  if (username == NULL || username[0] == '\0') {
    return false;
  }

  bson_t* query = BCON_NEW("username", BCON_UTF8(username));
  int64_t count = mongo_count_documents(MONGO_DB_NAME, COL_SESSIONS, query);
  bson_destroy(query);

  return (count > 0);
}
