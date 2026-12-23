#include "mjgps_mongo_helpers.h"

#include <string.h>

#include "mjgps.h"
#include "mongo.h"

/* 將 MongoDB BSON 文件安全轉換為 player_record 結構 */
void bson_to_record(const bson_t* doc, struct player_record* rec) {
  bson_iter_t iter;

  if (doc == NULL || rec == NULL) {
    return;
  }

  memset(rec, 0, sizeof(*rec));

  if (bson_iter_init_find(&iter, doc, "user_id") &&
      (BSON_ITER_HOLDS_INT64(&iter) || BSON_ITER_HOLDS_INT32(&iter))) {
    rec->id = (unsigned int)bson_iter_as_int64(&iter);
  }
  if (bson_iter_init_find(&iter, doc, "name") && BSON_ITER_HOLDS_UTF8(&iter)) {
    const char* str = bson_iter_utf8(&iter, NULL);
    if (str != NULL) {
      strncpy(rec->name, str, sizeof(rec->name) - 1);
      rec->name[sizeof(rec->name) - 1] = '\0';
    }
  }
  if (bson_iter_init_find(&iter, doc, "password") &&
      BSON_ITER_HOLDS_UTF8(&iter)) {
    const char* str = bson_iter_utf8(&iter, NULL);
    if (str != NULL) {
      strncpy(rec->password, str, sizeof(rec->password) - 1);
      rec->password[sizeof(rec->password) - 1] = '\0';
    }
  }
  if (bson_iter_init_find(&iter, doc, "money") &&
      (BSON_ITER_HOLDS_INT64(&iter) || BSON_ITER_HOLDS_INT32(&iter))) {
    rec->money = (long)bson_iter_as_int64(&iter);
  }
  if (bson_iter_init_find(&iter, doc, "level") &&
      (BSON_ITER_HOLDS_INT32(&iter) || BSON_ITER_HOLDS_INT64(&iter))) {
    rec->level = (int)bson_iter_as_int64(&iter);
  }
  if (bson_iter_init_find(&iter, doc, "login_count") &&
      (BSON_ITER_HOLDS_INT32(&iter) || BSON_ITER_HOLDS_INT64(&iter))) {
    rec->login_count = (int)bson_iter_as_int64(&iter);
  }
  if (bson_iter_init_find(&iter, doc, "game_count") &&
      (BSON_ITER_HOLDS_INT32(&iter) || BSON_ITER_HOLDS_INT64(&iter))) {
    rec->game_count = (int)bson_iter_as_int64(&iter);
  }
  if (bson_iter_init_find(&iter, doc, "regist_time") &&
      (BSON_ITER_HOLDS_INT64(&iter) || BSON_ITER_HOLDS_INT32(&iter))) {
    rec->regist_time = (time_t)bson_iter_as_int64(&iter);
  }
  if (bson_iter_init_find(&iter, doc, "last_login_time") &&
      (BSON_ITER_HOLDS_INT64(&iter) || BSON_ITER_HOLDS_INT32(&iter))) {
    rec->last_login_time = (time_t)bson_iter_as_int64(&iter);
  }
  if (bson_iter_init_find(&iter, doc, "last_login_from") &&
      BSON_ITER_HOLDS_UTF8(&iter)) {
    const char* str = bson_iter_utf8(&iter, NULL);
    if (str != NULL) {
      strncpy(rec->last_login_from, str, sizeof(rec->last_login_from) - 1);
      rec->last_login_from[sizeof(rec->last_login_from) - 1] = '\0';
    }
  }
}

/* 將 player_record 結構轉換為 MongoDB BSON 文件 */
bson_t* record_to_bson(const struct player_record* rec) {
  if (rec == NULL) {
    return NULL;
  }

  bson_t* doc = bson_new();

  /* 使用 user_id 作為自訂帳號編號，保留 _id 由 MongoDB 管理 */
  BSON_APPEND_INT64(doc, "user_id", (int64_t)rec->id);
  BSON_APPEND_UTF8(doc, "name", rec->name);
  BSON_APPEND_UTF8(doc, "password", rec->password);
  BSON_APPEND_INT64(doc, "money", (int64_t)rec->money);
  BSON_APPEND_INT32(doc, "level", rec->level);
  BSON_APPEND_INT32(doc, "login_count", rec->login_count);
  BSON_APPEND_INT32(doc, "game_count", rec->game_count);
  BSON_APPEND_INT64(doc, "regist_time", (int64_t)rec->regist_time);
  BSON_APPEND_INT64(doc, "last_login_time", (int64_t)rec->last_login_time);
  BSON_APPEND_UTF8(doc, "last_login_from", rec->last_login_from);

  return doc;
}
