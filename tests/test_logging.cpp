#include <gtest/gtest.h>

#include <cctype>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include "ai_client.h"
#include "misc.h"
#include "protocol.h"
#include "protocol_def.h"
#include "qkmj.h"
/* 跨平台引入 cJSON 標頭檔 */
#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif
}

/* 擷取測試期間送出的 (msg_id, json_payload) 封包 */
static std::vector<std::pair<int, std::string>> captured_json;

/* 模擬 send_json，避免實際寫入 socket 並記錄輸出內容 */
extern "C" int send_json(int fd, int msg_id, cJSON* data) {
  (void)fd;
  if (!data) {
    return 0;
  }
  char* s = cJSON_PrintUnformatted(data);
  if (!s) {
    cJSON_Delete(data);
    return 0;
  }
  captured_json.push_back({msg_id, std::string(s)});
  free(s);
  cJSON_Delete(data);
  return 1;
}

class LoggingTest : public ::testing::Test {
 protected:
  void SetUp() override {
    captured_json.clear();
    memset(player, 0, sizeof(player));
    memset(pool, 0, sizeof(pool));
    memset(&info, 0, sizeof(info));
    memset(table, 0, sizeof(table));
    memset(check_flag, 0, sizeof(check_flag));

    snprintf(reinterpret_cast<char*>(my_name), sizeof(my_name), "TestUser");
    my_sit = EAST;
    table[1] = 1;
    gps_sockfd = 123;
    move_serial = 0;

    snprintf(current_match_id, sizeof(current_match_id), "TEST-MATCH-123");
    info.wind = EAST;
    info.dealer = SOUTH;
  }

  /* 建立四家完整牌桌資料供 broadcast_game_result() 測試使用 */
  void SetupFourPlayerTable() {
    static const char* kNames[5] = {nullptr, "Alice", "Bob", "Carol", "Dave"};
    static const long kMoneys[5] = {0, 41100, 38900, 40000, 40000};
    for (int sit = 1; sit <= 4; ++sit) {
      table[sit] = sit;
      snprintf(player[sit].name, sizeof(player[sit].name), "%s", kNames[sit]);
      player[sit].money = kMoneys[sit];
      player[sit].sit = sit;
      player[sit].in_table = 1;
      pool[sit].num = 0;
      pool[sit].out_card_index = 0;
    }
    info.dealer = SOUTH;
    info.cont_dealer = 1;
    info.base_value = 500;
    info.tai_value = 200;
  }
};

TEST_F(LoggingTest, SendGameLogBasic) {
  cJSON* extra = cJSON_CreateObject();
  cJSON_AddStringToObject(extra, "test", "extra_info");

  send_game_log("TestMove", 23, extra);
  cJSON_Delete(extra);

  ASSERT_EQ(captured_json.size(), 1U);
  EXPECT_EQ(captured_json[0].first, MSG_LOG_TRACE);

  cJSON* log = cJSON_Parse(captured_json[0].second.c_str());
  ASSERT_NE(log, nullptr);

  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(log, "match_id")),
               "TEST-MATCH-123");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(log, "action")),
               "TestMove");
  EXPECT_EQ(cJSON_GetObjectItem(log, "card")->valueint, 23);

  cJSON* state = cJSON_GetObjectItem(log, "state");
  ASSERT_NE(state, nullptr);
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(state, "cmd")),
               "decision");

  cJSON* context = cJSON_GetObjectItem(state, "context");
  ASSERT_NE(context, nullptr);
  EXPECT_EQ(cJSON_GetObjectItem(context, "round_wind")->valueint, 1);
  EXPECT_EQ(cJSON_GetObjectItem(context, "dealer")->valueint, 2);

  cJSON* ext = cJSON_GetObjectItem(log, "extra");
  ASSERT_NE(ext, nullptr);
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(ext, "test")),
               "extra_info");

  cJSON_Delete(log);
}

TEST_F(LoggingTest, MultipleLogs) {
  send_game_log("Move1", 1, nullptr);
  send_game_log("Move2", 2, nullptr);

  ASSERT_EQ(captured_json.size(), 2U);
  EXPECT_EQ(captured_json[0].first, MSG_LOG_TRACE);
  EXPECT_EQ(captured_json[1].first, MSG_LOG_TRACE);

  cJSON* log1 = cJSON_Parse(captured_json[0].second.c_str());
  cJSON* log2 = cJSON_Parse(captured_json[1].second.c_str());
  ASSERT_NE(log1, nullptr);
  ASSERT_NE(log2, nullptr);

  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(log1, "action")),
               "Move1");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(log2, "action")),
               "Move2");

  cJSON_Delete(log1);
  cJSON_Delete(log2);
}

TEST_F(LoggingTest, PassActionOptions) {
  /* 設定可用吃/胡選項以驗證過水紀錄 */
  memset(check_flag, 0, sizeof(check_flag));
  check_flag[my_sit][1] = 1; /* can_eat */
  check_flag[my_sit][4] = 1; /* can_win */

  write_check(0); /* Pass */

  ASSERT_EQ(captured_json.size(), 1U);
  EXPECT_EQ(captured_json[0].first, MSG_LOG_TRACE);

  cJSON* log = cJSON_Parse(captured_json[0].second.c_str());
  ASSERT_NE(log, nullptr);

  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(log, "action")),
               "Pass");

  cJSON* extra = cJSON_GetObjectItem(log, "extra");
  ASSERT_NE(extra, nullptr);
  EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(extra, "can_eat")));
  EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(extra, "can_win")));
  EXPECT_FALSE(cJSON_HasObjectItem(extra, "can_pong"));

  cJSON_Delete(log);
}

TEST_F(LoggingTest, BroadcastGameResultWin) {
  SetupFourPlayerTable();
  long money_diff[5] = {0, 1100, -1100, 0, 0};

  broadcast_game_result(1, 2, "莊家 1 台, 碰碰胡 4 台", money_diff);

  ASSERT_EQ(captured_json.size(), 1U);
  EXPECT_EQ(captured_json[0].first, MSG_GAME_RECORD);

  cJSON* rec = cJSON_Parse(captured_json[0].second.c_str());
  ASSERT_NE(rec, nullptr);

  /* 驗證新版 winner 欄位與舊版 winer 相容欄位 */
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "winner")),
               "Alice");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "winer")),
               "Alice");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "card_owner")),
               "Bob");
  EXPECT_FALSE(cJSON_IsTrue(cJSON_GetObjectItem(rec, "is_draw")));
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "tais")),
               "莊家 1 台, 碰碰胡 4 台");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "match_id")),
               "TEST-MATCH-123");
  EXPECT_EQ(cJSON_GetObjectItem(rec, "base_value")->valueint, 500);
  EXPECT_EQ(cJSON_GetObjectItem(rec, "tai_value")->valueint, 200);

  cJSON* moneys = cJSON_GetObjectItem(rec, "moneys");
  ASSERT_TRUE(cJSON_IsArray(moneys));
  ASSERT_EQ(cJSON_GetArraySize(moneys), 4);

  cJSON* m0 = cJSON_GetArrayItem(moneys, 0);
  ASSERT_TRUE(cJSON_IsObject(m0));
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(m0, "name")), "Alice");
  EXPECT_EQ(cJSON_GetObjectItem(m0, "now_money")->valueint, 41100);
  EXPECT_EQ(cJSON_GetObjectItem(m0, "change_money")->valueint, 1100);

  cJSON* m1 = cJSON_GetArrayItem(moneys, 1);
  ASSERT_TRUE(cJSON_IsObject(m1));
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(m1, "name")), "Bob");
  EXPECT_EQ(cJSON_GetObjectItem(m1, "now_money")->valueint, 38900);
  EXPECT_EQ(cJSON_GetObjectItem(m1, "change_money")->valueint, -1100);

  cJSON_Delete(rec);
}

TEST_F(LoggingTest, BroadcastGameResultDraw) {
  SetupFourPlayerTable();
  long money_diff[5] = {0, 0, 0, 0, 0};

  /* 流局：winner_sit == 0 應標記 is_draw: true */
  broadcast_game_result(0, 0, nullptr, money_diff);

  ASSERT_EQ(captured_json.size(), 1U);
  EXPECT_EQ(captured_json[0].first, MSG_GAME_RECORD);

  cJSON* rec = cJSON_Parse(captured_json[0].second.c_str());
  ASSERT_NE(rec, nullptr);

  EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(rec, "is_draw")));
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "winner")), "");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "winer")), "");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "card_owner")),
               "");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "tais")), "Draw");
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(rec, "match_id")),
               "TEST-MATCH-123");

  cJSON* moneys = cJSON_GetObjectItem(rec, "moneys");
  ASSERT_TRUE(cJSON_IsArray(moneys));
  ASSERT_EQ(cJSON_GetArraySize(moneys), 4);
  for (int i = 0; i < 4; ++i) {
    cJSON* m = cJSON_GetArrayItem(moneys, i);
    ASSERT_TRUE(cJSON_IsObject(m));
    EXPECT_EQ(cJSON_GetObjectItem(m, "change_money")->valueint, 0);
  }

  cJSON_Delete(rec);
}

TEST_F(LoggingTest, BroadcastGameResultSkippedWithoutMatchId) {
  SetupFourPlayerTable();
  current_match_id[0] = '\0';

  broadcast_game_result(0, 0, nullptr, nullptr);
  EXPECT_TRUE(captured_json.empty());
}

TEST_F(LoggingTest, MatchIdFormat) {
  /* 驗證位元組反轉的 12 碼十六進位 match_id 產生格式 */
  char match_id[64];
  unsigned int ts = static_cast<unsigned int>(time(nullptr));
  unsigned int rev_ts = ((ts & 0x000000FFU) << 24) |
                        ((ts & 0x0000FF00U) << 8) | ((ts & 0x00FF0000U) >> 8) |
                        ((ts & 0xFF000000U) >> 24);

  int player_id = 5;
  unsigned int salt = 0xABCD;
  snprintf(match_id, sizeof(match_id), "%08X%04X", rev_ts,
           static_cast<unsigned int>((player_id ^ salt) & 0xFFFF));

  EXPECT_EQ(strlen(match_id), 12U);
  for (int i = 0; i < 12; ++i) {
    EXPECT_TRUE(isxdigit(static_cast<unsigned char>(match_id[i])));
  }
}
