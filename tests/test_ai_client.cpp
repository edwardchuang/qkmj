#include <gtest/gtest.h>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
#include "ai_client.h"
#include "qkmj.h"
}

// 每個測試案例執行前重置全域狀態
class AIClientTest : public ::testing::Test {
protected:
    void SetUp() override {
        memset(&player, 0, sizeof(player));
        memset(&pool, 0, sizeof(pool));
        memset(&info, 0, sizeof(info));
        memset(table, 0, sizeof(table));
        memset(check_flag, 0, sizeof(check_flag));
        ai_set_reasoning_engine(0);
        ai_set_gcp_session_name("");
        my_sit = 1;
        turn = 1;
        info.dealer = 1;
        info.wind = EAST;  // 東風（1-indexed，與 mjdef.h EAST=1 一致）

        // 初始化四家座位對應
        table[1] = 1;  // 本機玩家
        table[2] = 2;
        table[3] = 3;
        table[4] = 4;

        // 初始化測試玩家名稱
        snprintf(player[1].name, sizeof(player[1].name), "%s", "Hero");
        snprintf(player[2].name, sizeof(player[2].name), "%s", "Villain1");
        snprintf(player[3].name, sizeof(player[3].name), "%s", "Villain2");
        snprintf(player[4].name, sizeof(player[4].name), "%s", "Villain3");
        snprintf(reinterpret_cast<char*>(my_name), sizeof(my_name), "%s", "Hero");
    }

    void TearDown() override {
        ai_set_reasoning_engine(0);
        ai_set_gcp_session_name("");
    }
};

TEST_F(AIClientTest, ParseDecisionDiscard) {
    const char* json = "{\"action\": \"discard\", \"card\": 23}";
    ai_decision_t decision = ai_parse_decision(json);
    
    EXPECT_EQ(decision.action, AI_ACTION_DISCARD);
    EXPECT_EQ(decision.card, 23);
}

TEST_F(AIClientTest, ParseDecisionEat) {
    const char* json = "{\"action\": \"eat\", \"card\": 23, \"meld_cards\": [24, 25]}";
    ai_decision_t decision = ai_parse_decision(json);
    
    EXPECT_EQ(decision.action, AI_ACTION_EAT);
    EXPECT_EQ(decision.card, 23);
    EXPECT_EQ(decision.meld_cards[0], 24);
    EXPECT_EQ(decision.meld_cards[1], 25);
}

TEST_F(AIClientTest, ParseDecisionWrappedArrayWithMarkdown) {
    const char* json = "[{\"content\": {\"parts\": [{\"text\": \"```json\\n{\\\"action\\\": \\\"discard\\\", \\\"card\\\": 33}\\n```\"}]}}]";
    ai_decision_t decision = ai_parse_decision(json);
    
    EXPECT_EQ(decision.action, AI_ACTION_DISCARD);
    EXPECT_EQ(decision.card, 33);
}

TEST_F(AIClientTest, ParseDecisionMarkdownDirect) {
    const char* json = "```json\n{\"action\": \"pong\", \"card\": 15}\n```";
    ai_decision_t decision = ai_parse_decision(json);
    
    EXPECT_EQ(decision.action, AI_ACTION_PONG);
    EXPECT_EQ(decision.card, 15);
}

TEST_F(AIClientTest, ParseDecisionPass) {
    const char* json = "{\"action\": \"pass\"}";
    ai_decision_t decision = ai_parse_decision(json);
    
    EXPECT_EQ(decision.action, AI_ACTION_PASS);
}

TEST_F(AIClientTest, SerializeStateDiscardPhase) {
    // Setup hand
    pool[1].num = 2;
    pool[1].card[0] = 11;
    pool[1].card[1] = 12;
    
    // Setup flags
    check_flag[1][4] = 1; // Can Win
    check_flag[1][3] = 0; // Cannot Kang
    
    char* json_str = ai_serialize_state(AI_PHASE_DISCARD, 13, 0);
    ASSERT_NE(json_str, nullptr);
    
    // Simple string check
    std::string s(json_str);
    EXPECT_NE(s.find("\"cmd\":\"decision\""), std::string::npos);
    EXPECT_NE(s.find("\"phase\":\"discard\""), std::string::npos);
    EXPECT_NE(s.find("\"new_card\":13"), std::string::npos);
    
    // Check legal actions
    EXPECT_NE(s.find("\"can_discard\":true"), std::string::npos);
    EXPECT_NE(s.find("\"can_win\":true"), std::string::npos);
    EXPECT_NE(s.find("\"can_kang\":false"), std::string::npos);
    
    free(json_str);
}

TEST_F(AIClientTest, SerializeStateClaimPhase) {
    // Setup legal action
    check_flag[1][1] = 1; // Can Eat
    check_flag[1][4] = 1; // Can Win
    
    char* json_str = ai_serialize_state(AI_PHASE_CLAIM, 23, 2);
    ASSERT_NE(json_str, nullptr);
    
    std::string s(json_str);
    EXPECT_NE(s.find("\"phase\":\"claim\""), std::string::npos);
    EXPECT_NE(s.find("\"new_card\":23"), std::string::npos);
    EXPECT_NE(s.find("\"from_seat\":2"), std::string::npos);
    EXPECT_NE(s.find("\"can_eat\":true"), std::string::npos);
    EXPECT_NE(s.find("\"can_pong\":false"), std::string::npos);
    EXPECT_NE(s.find("\"can_win\":true"), std::string::npos);
    
    free(json_str);
}

TEST_F(AIClientTest, ParseDecisionInvalid) {
    const char* json = "this is not json";
    ai_decision_t decision = ai_parse_decision(json);
    
    EXPECT_EQ(decision.action, AI_ACTION_NONE);
}

TEST_F(AIClientTest, SerializeRequestLegacy) {
    const char* inner = "{\"cmd\":\"decision\",\"test\":1}";
    cJSON* wrapped = ai_serialize_request(inner);
    ASSERT_NE(wrapped, nullptr);
    
    char* s = cJSON_PrintUnformatted(wrapped);
    std::string str(s);
    EXPECT_NE(str.find("\"appName\":\"agent\""), std::string::npos);
    EXPECT_NE(str.find("\"text\":\"{\\\"cmd\\\":\\\"decision\\\",\\\"test\\\":1}\""), std::string::npos);
    
    free(s);
    cJSON_Delete(wrapped);
}

TEST_F(AIClientTest, SerializeRequestReasoningEngine) {
    ai_set_reasoning_engine(1);
    const char* inner = "{\"cmd\":\"decision\",\"test\":1}";
    cJSON* wrapped = ai_serialize_request(inner);
    ASSERT_NE(wrapped, nullptr);

    char* s = cJSON_PrintUnformatted(wrapped);
    ASSERT_NE(s, nullptr);
    std::string str(s);
    EXPECT_NE(str.find("\"class_method\":\"query\""), std::string::npos);
    // Reasoning Engine 模式將內部 JSON 字串封裝於 input.message 欄位
    EXPECT_NE(str.find("\"input\":{"), std::string::npos);
    EXPECT_NE(str.find("\"message\":\"{\\\"cmd\\\":\\\"decision\\\",\\\"test\\\":1}\""), std::string::npos);
    // 未設定 Agent Engine Session 名稱時不應附加 session_id
    cJSON* input = cJSON_GetObjectItem(wrapped, "input");
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(cJSON_GetObjectItem(input, "session_id"), nullptr);

    free(s);
    cJSON_Delete(wrapped);
}

TEST_F(AIClientTest, SerializeRequestReasoningEngineWithSessionId) {
    ai_set_reasoning_engine(1);
    const char* expected_sid = "projects/test-proj/locations/us-central1/reasoningEngines/123/sessions/456";
    ai_set_gcp_session_name(expected_sid);

    const char* inner = "{\"cmd\":\"decision\",\"test\":2}";
    cJSON* wrapped = ai_serialize_request(inner);
    ASSERT_NE(wrapped, nullptr);

    cJSON* input = cJSON_GetObjectItem(wrapped, "input");
    ASSERT_TRUE(cJSON_IsObject(input));
    cJSON* sid = cJSON_GetObjectItem(input, "session_id");
    ASSERT_TRUE(cJSON_IsString(sid));
    EXPECT_STREQ(sid->valuestring, expected_sid);

    cJSON* msg = cJSON_GetObjectItem(input, "message");
    ASSERT_TRUE(cJSON_IsString(msg));
    EXPECT_STREQ(msg->valuestring, inner);

    cJSON_Delete(wrapped);
}

TEST_F(AIClientTest, ParseDecisionObjectWithThoughtPart) {
    // Gemini include_thoughts=True：parts[0] 為思考片段（含干擾 JSON），parts[1] 才是正式決策
    const char* json =
        "{\"content\": {\"parts\": ["
        "{\"thought\": true, \"text\": \"分析中，先考慮 {\\\"action\\\": \\\"pass\\\"} 但紅中是孤張...\"},"
        "{\"text\": \"```json\\n{\\\"action\\\": \\\"discard\\\", \\\"card\\\": 41}\\n```\"}"
        "]}}";
    ai_decision_t decision = ai_parse_decision(json);

    EXPECT_EQ(decision.action, AI_ACTION_DISCARD);
    EXPECT_EQ(decision.card, 41);
}

TEST_F(AIClientTest, ParseDecisionArrayWithThoughtParts) {
    // 陣列包裝格式：第一筆僅含思考片段，第二筆含思考片段與正式吃牌決策
    const char* json =
        "["
        "{\"content\": {\"parts\": [{\"thought\": true, \"text\": \"先檢查能否吃牌\"}]}},"
        "{\"content\": {\"parts\": ["
        "{\"thought\": true, \"text\": \"確認順子 12-13-14\"},"
        "{\"text\": \"{\\\"action\\\": \\\"eat\\\", \\\"card\\\": 14, \\\"meld_cards\\\": [12, 13]}\"}"
        "]}}"
        "]";
    ai_decision_t decision = ai_parse_decision(json);

    EXPECT_EQ(decision.action, AI_ACTION_EAT);
    EXPECT_EQ(decision.card, 14);
    EXPECT_EQ(decision.meld_cards[0], 12);
    EXPECT_EQ(decision.meld_cards[1], 13);
}

TEST_F(AIClientTest, ParseDecisionSseMultiEventWithThought) {
    // SSE 多事件串流：首個 data 事件為思考內容，第二個 data 事件為正式決策
    const char* sse =
        "data: {\"content\": {\"parts\": [{\"thought\": true, \"text\": \"評估放槍風險...\"}]}}\n\n"
        "data: {\"content\": {\"parts\": [{\"text\": \"{\\\"action\\\": \\\"pong\\\", \\\"card\\\": 31}\"}]}}\n\n";
    ai_decision_t decision = ai_parse_decision(sse);

    EXPECT_EQ(decision.action, AI_ACTION_PONG);
    EXPECT_EQ(decision.card, 31);
}

TEST_F(AIClientTest, ParseDecisionThoughtOnlyReturnsNone) {
    // 若回應中僅包含 thought=true 片段，不應誤將思考中的 JSON 視為正式決策
    const char* json =
        "{\"content\": {\"parts\": ["
        "{\"thought\": true, \"text\": \"{\\\"action\\\": \\\"discard\\\", \\\"card\\\": 11}\"}"
        "]}}";
    ai_decision_t decision = ai_parse_decision(json);

    EXPECT_EQ(decision.action, AI_ACTION_NONE);
}

TEST_F(AIClientTest, SerializeStatePopulatesDiscardsAndWind) {
    pool[1].num = 2;
    pool[1].card[0] = 1;
    pool[1].card[1] = 2;
    pool[1].discards[0] = 31;
    pool[1].discards[1] = 41;
    pool[1].discards[2] = 9;
    pool[1].discard_count = 3;

    pool[2].num = 16;
    pool[2].discards[0] = 11;
    pool[2].discards[1] = 19;
    pool[2].discard_count = 2;

    char* json_str = ai_serialize_state(AI_PHASE_DISCARD, 3, 0);
    ASSERT_NE(json_str, nullptr);

    cJSON* root = cJSON_Parse(json_str);
    ASSERT_NE(root, nullptr);

    cJSON* context = cJSON_GetObjectItem(root, "context");
    ASSERT_TRUE(cJSON_IsObject(context));
    cJSON* round_wind = cJSON_GetObjectItem(context, "round_wind");
    ASSERT_TRUE(cJSON_IsNumber(round_wind));
    EXPECT_EQ(round_wind->valueint, EAST);

    cJSON* players = cJSON_GetObjectItem(root, "players");
    ASSERT_TRUE(cJSON_IsArray(players));
    ASSERT_EQ(cJSON_GetArraySize(players), 4);

    // 驗證座位 1 之牌河紀錄 [31, 41, 9]
    cJSON* p1 = cJSON_GetArrayItem(players, 0);
    cJSON* d1 = cJSON_GetObjectItem(p1, "discards");
    ASSERT_TRUE(cJSON_IsArray(d1));
    ASSERT_EQ(cJSON_GetArraySize(d1), 3);
    EXPECT_EQ(cJSON_GetArrayItem(d1, 0)->valueint, 31);
    EXPECT_EQ(cJSON_GetArrayItem(d1, 1)->valueint, 41);
    EXPECT_EQ(cJSON_GetArrayItem(d1, 2)->valueint, 9);

    // 驗證座位 2 之牌河紀錄 [11, 19]
    cJSON* p2 = cJSON_GetArrayItem(players, 1);
    cJSON* d2 = cJSON_GetObjectItem(p2, "discards");
    ASSERT_TRUE(cJSON_IsArray(d2));
    ASSERT_EQ(cJSON_GetArraySize(d2), 2);
    EXPECT_EQ(cJSON_GetArrayItem(d2, 0)->valueint, 11);
    EXPECT_EQ(cJSON_GetArrayItem(d2, 1)->valueint, 19);

    // 驗證座位 3 無出牌紀錄為空陣列
    cJSON* p3 = cJSON_GetArrayItem(players, 2);
    cJSON* d3 = cJSON_GetObjectItem(p3, "discards");
    ASSERT_TRUE(cJSON_IsArray(d3));
    EXPECT_EQ(cJSON_GetArraySize(d3), 0);

    cJSON_Delete(root);
    free(json_str);
}
