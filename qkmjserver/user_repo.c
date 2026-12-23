/*
 * 玩家帳號資料倉儲層實作（集中封裝 MongoDB users 與 counters 存取邏輯）
 */
#include "user_repo.h"

#include <string.h>

#include "mjgps_mongo_helpers.h"
#include "mongo.h"

/* 依使用者名稱查詢帳號紀錄 */
bool user_repo_find_by_name(const char* name, struct player_record* out) {
  if (name == NULL || name[0] == '\0') {
    if (out != NULL) {
      memset(out, 0, sizeof(*out));
    }
    return false;
  }

  bson_t* query = BCON_NEW("name", BCON_UTF8(name));
  bson_t* doc =
      mongo_find_document(MONGO_DB_NAME, MONGO_COLLECTION_USERS, query);
  bson_destroy(query);

  if (doc != NULL) {
    if (out != NULL) {
      bson_to_record(doc, out);
    }
    bson_destroy(doc);
    return true;
  }

  if (out != NULL) {
    memset(out, 0, sizeof(*out));
  }
  return false;
}

/* 依使用者編號 (user_id) 查詢帳號紀錄 */
bool user_repo_find_by_id(unsigned int id, struct player_record* out) {
  bson_t* query = BCON_NEW("user_id", BCON_INT64((int64_t)id));
  bson_t* doc =
      mongo_find_document(MONGO_DB_NAME, MONGO_COLLECTION_USERS, query);
  bson_destroy(query);

  if (doc != NULL) {
    if (out != NULL) {
      bson_to_record(doc, out);
    }
    bson_destroy(doc);
    return true;
  }

  if (out != NULL) {
    memset(out, 0, sizeof(*out));
  }
  return false;
}

/* 將玩家帳號紀錄儲存（Upsert）回 MongoDB */
bool user_repo_save(const struct player_record* rec) {
  if (rec == NULL) {
    return false;
  }

  bson_t* query = BCON_NEW("user_id", BCON_INT64((int64_t)rec->id));
  bson_t* doc = record_to_bson(rec);
  bool ok = false;

  if (doc != NULL) {
    ok = mongo_replace_document(MONGO_DB_NAME, MONGO_COLLECTION_USERS, query,
                                doc);
    bson_destroy(doc);
  }
  bson_destroy(query);
  return ok;
}

/* 依使用者編號 (user_id) 刪除帳號紀錄 */
bool user_repo_delete(unsigned int id) {
  bson_t* query = BCON_NEW("user_id", BCON_INT64((int64_t)id));
  bool ok = mongo_delete_document(MONGO_DB_NAME, MONGO_COLLECTION_USERS, query);
  bson_destroy(query);
  return ok;
}

/* 取得下一個遞增的使用者編號 (user_id) */
int64_t user_repo_next_id(void) {
  return mongo_get_next_sequence(MONGO_DB_NAME, MONGO_SEQUENCE_USERID);
}

/* 計算註冊使用者總人數 */
int64_t user_repo_count_all(void) {
  bson_t* query = bson_new();
  int64_t count =
      mongo_count_documents(MONGO_DB_NAME, MONGO_COLLECTION_USERS, query);
  bson_destroy(query);
  return count;
}

/* 計算符合局數門檻（及可選金額門檻）的排名玩家人數 */
int64_t user_repo_count_ranked(int min_games, long min_money_gt,
                               bool filter_money) {
  bson_t* query;
  if (filter_money) {
    query = BCON_NEW("game_count", "{", "$gte", BCON_INT32(min_games), "}",
                     "money", "{", "$gt", BCON_INT64((int64_t)min_money_gt),
                     "}");
  } else {
    query = BCON_NEW("game_count", "{", "$gte", BCON_INT32(min_games), "}");
  }

  int64_t count =
      mongo_count_documents(MONGO_DB_NAME, MONGO_COLLECTION_USERS, query);
  bson_destroy(query);
  return count;
}

/* 依查詢條件建立使用者集合的 MongoDB 游標 */
mongoc_cursor_t* user_repo_find_cursor(const bson_t* filter) {
  if (filter == NULL) {
    bson_t* empty = bson_new();
    mongoc_cursor_t* cursor =
        mongo_find_documents(MONGO_DB_NAME, MONGO_COLLECTION_USERS, empty);
    bson_destroy(empty);
    return cursor;
  }
  return mongo_find_documents(MONGO_DB_NAME, MONGO_COLLECTION_USERS, filter);
}
