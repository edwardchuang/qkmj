#include <gtest/gtest.h>

#include <algorithm>  // 避免 bson-macros.h 於 extern "C" 內引入 C++ 標頭
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <thread>

extern "C" {
#include "logger.h"
#include "mongo.h"
#include "session_manager.h"
}

/* 工作階段管理員整合測試夾具 */
class SessionManagerTest : public ::testing::Test {
 protected:
  /* 測試套件啟動前建立 MongoDB 連線 */
  static void SetUpTestSuite() {
    const char* env_uri = std::getenv("MONGO_URI");
    const char* uri = env_uri ? env_uri : "mongodb://localhost:27017";

    bool connected = mongo_connect(uri);
    if (!connected) {
      std::cerr << "Failed to connect to MongoDB at " << uri << std::endl;
    }

    session_mgmt_init();
  }

  /* 測試套件結束後關閉 MongoDB 連線 */
  static void TearDownTestSuite() {
    session_mgmt_cleanup();
    mongo_disconnect();
  }

  /* 每項測試前清空 active_sessions 集合 */
  void SetUp() override {
    mongo_drop_collection(MONGO_DB_NAME, "active_sessions");
  }

  /* 每項測試後清空 active_sessions 集合 */
  void TearDown() override {
    mongo_drop_collection(MONGO_DB_NAME, "active_sessions");
  }
};

TEST_F(SessionManagerTest, CreateAndCheckOnline) {
  const char* user = "testuser_1";
  const char* server = "server_1";
  const char* ip = "127.0.0.1";
  long money = 1000;

  EXPECT_FALSE(session_is_online(user));

  bool created = session_create(user, server, ip, money);
  ASSERT_TRUE(created);

  EXPECT_TRUE(session_is_online(user));
}

TEST_F(SessionManagerTest, DestroySession) {
  const char* user = "testuser_2";
  session_create(user, "srv1", "1.1.1.1", 500);
  EXPECT_TRUE(session_is_online(user));

  bool destroyed = session_destroy(user);
  EXPECT_TRUE(destroyed);

  EXPECT_FALSE(session_is_online(user));
}

TEST_F(SessionManagerTest, UpdateStatus) {
  const char* user = "testuser_3";
  session_create(user, "srv1", "1.1.1.1", 500);

  bool updated =
      session_update_status(user, SESSION_STATUS_PLAYING, "table_leader_1");
  EXPECT_TRUE(updated);
  EXPECT_TRUE(session_is_online(user));

  /* 測試回到大廳時清除 current_table */
  bool back_to_lobby =
      session_update_status(user, SESSION_STATUS_LOBBY, nullptr);
  EXPECT_TRUE(back_to_lobby);
  EXPECT_TRUE(session_is_online(user));
}

TEST_F(SessionManagerTest, Heartbeat) {
  const char* user = "testuser_4";
  session_create(user, "srv1", "1.1.1.1", 500);

  bool hb = session_heartbeat(user);
  EXPECT_TRUE(hb);
}

TEST_F(SessionManagerTest, DuplicateSessionUpsert) {
  const char* user = "testuser_5";
  session_create(user, "srv1", "1.1.1.1", 500);

  bool created_again = session_create(user, "srv2", "2.2.2.2", 600);
  EXPECT_TRUE(created_again);

  EXPECT_TRUE(session_is_online(user));
}

TEST_F(SessionManagerTest, DestroyByServer) {
  const char* server_a = "host-a:1001";
  const char* server_b = "host-b:2002";

  ASSERT_TRUE(session_create("user_a1", server_a, "10.0.0.1", 1000));
  ASSERT_TRUE(session_create("user_a2", server_a, "10.0.0.2", 2000));
  ASSERT_TRUE(session_create("user_b1", server_b, "10.0.0.3", 3000));

  EXPECT_TRUE(session_is_online("user_a1"));
  EXPECT_TRUE(session_is_online("user_a2"));
  EXPECT_TRUE(session_is_online("user_b1"));

  /* 僅清除 server_a 所屬工作階段，不可影響其他伺服器執行個體 */
  EXPECT_TRUE(session_destroy_by_server(server_a));

  EXPECT_FALSE(session_is_online("user_a1"));
  EXPECT_FALSE(session_is_online("user_a2"));
  EXPECT_TRUE(session_is_online("user_b1"));

  /* 無效參數應安全回傳 false */
  EXPECT_FALSE(session_destroy_by_server(nullptr));
  EXPECT_FALSE(session_destroy_by_server(""));
}
