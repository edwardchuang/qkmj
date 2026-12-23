#ifndef QKMJSERVER_USER_REPO_H_
#define QKMJSERVER_USER_REPO_H_

#include <bson/bson.h>
#include <mongoc/mongoc.h>
#include <stdbool.h>
#include <stdint.h>

#include "mjgps.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 玩家帳號資料倉儲層（無狀態設計，透過顯式 struct player_record 指標傳遞資料）
 */

/* 依使用者名稱查詢帳號紀錄；若 out 非 NULL 則寫入結果，找不到回傳 false */
bool user_repo_find_by_name(const char* name, struct player_record* out);

/* 依使用者編號 (user_id) 查詢帳號紀錄；若 out 非 NULL 則寫入結果 */
bool user_repo_find_by_id(unsigned int id, struct player_record* out);

/* 將玩家帳號紀錄儲存（Upsert）回 MongoDB */
bool user_repo_save(const struct player_record* rec);

/* 依使用者編號 (user_id) 刪除帳號紀錄 */
bool user_repo_delete(unsigned int id);

/* 取得下一個遞增的使用者編號 (user_id)，失敗時回傳 -1 */
int64_t user_repo_next_id(void);

/* 計算註冊使用者總人數，失敗時回傳 -1 */
int64_t user_repo_count_all(void);

/*
 * 計算符合排名資格的玩家人數（game_count >= min_games）。
 * 若 filter_money 為 true，則額外篩選 money > min_money_gt。
 */
int64_t user_repo_count_ranked(int min_games, long min_money_gt,
                               bool filter_money);

/* 依查詢條件建立使用者集合的 MongoDB 游標（呼叫端負責呼叫 mongoc_cursor_destroy） */
mongoc_cursor_t* user_repo_find_cursor(const bson_t* filter);

#ifdef __cplusplus
}
#endif

#endif  /* QKMJSERVER_USER_REPO_H_ */
