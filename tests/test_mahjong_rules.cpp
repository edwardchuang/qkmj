#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

extern "C" {
#include "mjdef.h"
#include "protocol.h"
#include "protocol_def.h"
#include "qkmj.h"
}

namespace {

/* 記錄 check.c 回呼呼叫情形的測試監測結構 */
struct CheckCallSpy {
  int make_calls = 0;
  int last_make_sit = 0;
  int last_make_card = 0;

  int epk_calls = 0;
  int last_epk_check = 0;

  int newcard_calls = 0;
  int last_newcard_sit = 0;
  int last_newcard_type = 0;

  int flower_calls = 0;
  int last_flower_sit = 0;
  int last_flower_card = 0;

  int change_card_calls = 0;
  int last_change_pos = -1;
  int last_change_card = 0;

  void Reset() {
    make_calls = 0;
    last_make_sit = 0;
    last_make_card = 0;
    epk_calls = 0;
    last_epk_check = 0;
    newcard_calls = 0;
    last_newcard_sit = 0;
    last_newcard_type = 0;
    flower_calls = 0;
    last_flower_sit = 0;
    last_flower_card = 0;
    change_card_calls = 0;
    last_change_pos = -1;
    last_change_card = 0;
  }
};

CheckCallSpy g_spy;

/* 與 qkmj.c 一致的標準台數表初始設定 */
struct TaiInitEntry {
  const char* name;
  int score;
};

constexpr TaiInitEntry kStandardTaiTable[53] = {
    {"莊家", 1},      {"門清", 1},     {"自摸", 1},     {"斷么九", 1},
    {"一杯口", 1},    {"槓上開花", 1}, {"海底摸月", 1}, {"河底撈魚", 1},
    {"搶槓", 1},      {"東風", 1},     {"南風", 1},     {"西風", 1},
    {"北風", 1},      {"紅中", 1},     {"白板", 1},     {"青發", 1},
    {"花牌", 1},      {"東風東", 2},   {"南風南", 2},   {"西風西", 2},
    {"北風北", 2},    {"春夏秋冬", 2}, {"梅蘭菊竹", 2}, {"全求人", 2},
    {"平胡", 2},      {"混全帶么", 2}, {"三色同順", 2}, {"一條龍", 2},
    {"二杯口", 2},    {"三暗刻", 2},   {"三槓子", 2},   {"三色同刻", 2},
    {"門清自摸", 3},  {"碰碰胡", 4},   {"混一色", 4},   {"純全帶么", 4},
    {"混老頭", 4},    {"小三元", 4},   {"四暗刻", 6},   {"四槓子", 6},
    {"大三元", 8},    {"小四喜", 8},   {"清一色", 8},   {"字一色", 8},
    {"七搶一", 8},    {"五暗刻", 8},   {"清老頭", 8},   {"大四喜", 16},
    {"八仙過海", 16}, {"天胡", 16},    {"地胡", 16},    {"人胡", 16},
    {"連  拉  ", 2},
};

}  // namespace

/* 提供 check.c 所需的最小 UI 與牌桌回呼 stub（依跨分支建置合約置於本測試檔） */
extern "C" {

int next_turn(int current_turn) {
  for (int step = 0; step < 4; ++step) {
    current_turn++;
    if (current_turn > 4) {
      current_turn = 1;
    }
    if (table[current_turn] != 0) {
      return current_turn;
    }
  }
  return current_turn;
}

void draw_flower(int sit, int card) {
  g_spy.flower_calls++;
  g_spy.last_flower_sit = sit;
  g_spy.last_flower_card = card;
}

void change_card(int position, int card) {
  g_spy.change_card_calls++;
  g_spy.last_change_pos = position;
  g_spy.last_change_card = card;
  if (my_sit >= 1 && my_sit <= 4 && position >= 0 && position < 20) {
    pool[my_sit].card[position] = static_cast<char>(card);
  }
}

void show_num(int x, int y, int num, int color_attr) {
  (void)x;
  (void)y;
  (void)num;
  (void)color_attr;
}

void show_card(int card, int x, int y, int color_attr) {
  (void)card;
  (void)x;
  (void)y;
  (void)color_attr;
}

void return_cursor() {}

void process_make(int sit, int card) {
  g_spy.make_calls++;
  g_spy.last_make_sit = sit;
  g_spy.last_make_card = card;
}

void process_epk(int check) {
  g_spy.epk_calls++;
  g_spy.last_epk_check = check;
}

void show_newcard(int sit, int type) {
  g_spy.newcard_calls++;
  g_spy.last_newcard_sit = sit;
  g_spy.last_newcard_type = type;
}

}  // extern "C"

class MahjongRulesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    g_spy.Reset();
    std::memset(player, 0, sizeof(player));
    std::memset(pool, 0, sizeof(pool));
    std::memset(&info, 0, sizeof(info));
    std::memset(table, 0, sizeof(table));
    std::memset(check_flag, 0, sizeof(check_flag));
    std::memset(in_check, 0, sizeof(in_check));
    std::memset(check_for, 0, sizeof(check_for));
    std::memset(card_comb, 0, sizeof(card_comb));
    std::memset(mj, 0, sizeof(mj));
    std::memset(tai, 0, sizeof(tai));

    /* 預設所有 sockfd 為 -1，避免 send_json 誤寫入 fd 0 */
    for (int i = 0; i < MAX_PLAYER; ++i) {
      player[i].sockfd = -1;
    }

    /* 初始化標準台數表（與 qkmj.c 完全一致） */
    for (int i = 0; i <= 52; ++i) {
      std::snprintf(tai[i].name, sizeof(tai[i].name), "%s",
                    kStandardTaiTable[i].name);
      tai[i].score = kStandardTaiTable[i].score;
      tai[i].flag = 0;
    }

    /* 預設四家滿桌（座位 1 為本機桌長 player[1]） */
    for (int sit = 1; sit <= 4; ++sit) {
      table[sit] = sit;
      player[sit].sit = sit;
      pool[sit].door_wind = static_cast<char>(sit);
    }

    my_sit = 1;
    turn = 1;
    card_owner = 2;
    current_card = 0;
    in_kang = 0;
    card_point = 50;
    getting_card = 0;
    next_player_request = 0;
    comb_num = 0;
    in_join = 0;
    in_serv = 1;
    play_mode = WAIT_CARD;

    /* 預設東風圈、南家（座位 2）為莊家，避免座位 1 測試無意間加上莊家台 */
    info.wind = EAST;
    info.dealer = SOUTH;
    info.cont_dealer = 0;
  }

  /* 設定指定座位之手牌並自動排序（與實戰手牌排列一致） */
  void SetHand(int sit, std::vector<int> cards, bool sort_hand = true) {
    if (sort_hand) {
      std::sort(cards.begin(), cards.end());
    }
    pool[sit].num = static_cast<int>(cards.size());
    std::memset(pool[sit].card, 0, sizeof(pool[sit].card));
    for (size_t i = 0; i < cards.size() && i < 20; ++i) {
      pool[sit].card[i] = static_cast<char>(cards[i]);
    }
  }

  /* 新增一組副露（吃／碰／槓）至指定座位 */
  void AddOutMeld(int sit, int type, int c1, int c2, int c3, int c4 = 0) {
    int idx = pool[sit].out_card_index;
    ASSERT_LT(idx, 10);
    std::memset(pool[sit].out_card[idx], 0, sizeof(pool[sit].out_card[idx]));
    pool[sit].out_card[idx][0] = static_cast<char>(type);
    pool[sit].out_card[idx][1] = static_cast<char>(c1);
    pool[sit].out_card[idx][2] = static_cast<char>(c2);
    pool[sit].out_card[idx][3] = static_cast<char>(c3);
    pool[sit].out_card[idx][4] = static_cast<char>(c4);
    pool[sit].out_card[idx][5] = 0;
    pool[sit].out_card_index = idx + 1;
  }

  void AddPong(int sit, int card) { AddOutMeld(sit, PONG, card, card, card); }

  void AddKang(int sit, int kang_type, int card) {
    AddOutMeld(sit, kang_type, card, card, card, card);
  }

  /* 吃牌格式與 checkscr.c 一致：7=[c+1,c,c+2], 8=[c-1,c,c+1], 9=[c-2,c,c-1] */
  void AddEatLow(int sit, int low) { AddOutMeld(sit, 7, low + 1, low, low + 2); }
  void AddEatMid(int sit, int low) { AddOutMeld(sit, 8, low, low + 1, low + 2); }
  void AddEatHigh(int sit, int low) {
    AddOutMeld(sit, 9, low, low + 2, low + 1);
  }

  /* 取得所有拆牌組合中總台數最高者之索引 */
  int BestCombIndex() const {
    int best = 0;
    for (int i = 1; i < comb_num; ++i) {
      if (card_comb[i].tai_sum > card_comb[best].tai_sum) {
        best = i;
      }
    }
    return best;
  }

  /* 中性 16 張門清手牌（胡 29 九筒；不觸發斷么／平胡／混一色／盃口等額外台） */
  std::vector<int> NeutralHand16() const {
    return {1, 2, 3, 12, 13, 14, 15, 16, 17, 24, 25, 26, 27, 28, 31, 31};
  }
};

/* ==========================================================================
 * check.c 單元測試：search_card / check_eat / check_pong / check_kang /
 *                  check_card / check_begin_flower / check_flower /
 *                  compare_check
 * ========================================================================== */

TEST_F(MahjongRulesTest, SearchCardFoundNotFoundAndZero) {
  SetHand(1, {1, 5, 14, 29, 31, 41});

  EXPECT_EQ(search_card(1, 0), 0);
  EXPECT_EQ(search_card(1, 1), 0);
  EXPECT_EQ(search_card(1, 14), 2);
  EXPECT_EQ(search_card(1, 41), 5);
  EXPECT_EQ(search_card(1, 9), -1);
  EXPECT_EQ(search_card(1, 43), -1);
}

TEST_F(MahjongRulesTest, CheckEatOnlyNextPlayerCanEat) {
  SetHand(1, {2, 3});
  SetHand(2, {2, 3});
  SetHand(3, {2, 3});
  SetHand(4, {2, 3});

  turn = 1;
  EXPECT_FALSE(check_eat(1, 1));
  EXPECT_TRUE(check_eat(2, 1));
  EXPECT_FALSE(check_eat(3, 1));
  EXPECT_FALSE(check_eat(4, 1));

  /* 驗證座位 4 輪轉回座位 1 */
  turn = 4;
  EXPECT_TRUE(check_eat(1, 1));
  EXPECT_FALSE(check_eat(2, 1));
  EXPECT_FALSE(check_eat(3, 1));
  EXPECT_FALSE(check_eat(4, 1));
}

TEST_F(MahjongRulesTest, CheckEatLowMidHighAndTerminals) {
  turn = 4; /* 下一家為座位 1 */

  /* 中段牌（3~7）：低、中、高三種順子皆可吃 */
  SetHand(1, {3, 4});
  EXPECT_TRUE(check_eat(1, 5)); /* 3-4-[5] 高吃 */
  SetHand(1, {4, 6});
  EXPECT_TRUE(check_eat(1, 5)); /* 4-[5]-6 中吃 */
  SetHand(1, {6, 7});
  EXPECT_TRUE(check_eat(1, 5)); /* [5]-6-7 低吃 */
  SetHand(1, {3, 7});
  EXPECT_FALSE(check_eat(1, 5));

  /* 邊張 1（僅 [1]-2-3） */
  SetHand(1, {2, 3});
  EXPECT_TRUE(check_eat(1, 1));
  SetHand(1, {2, 4});
  EXPECT_FALSE(check_eat(1, 1));

  /* 牌 2（1-[2]-3 或 [2]-3-4） */
  SetHand(1, {1, 3});
  EXPECT_TRUE(check_eat(1, 2));
  SetHand(1, {3, 4});
  EXPECT_TRUE(check_eat(1, 2));
  SetHand(1, {1, 4});
  EXPECT_FALSE(check_eat(1, 2));

  /* 牌 8（6-7-[8] 或 7-[8]-9） */
  SetHand(1, {16, 17});
  EXPECT_TRUE(check_eat(1, 18));
  SetHand(1, {17, 19});
  EXPECT_TRUE(check_eat(1, 18));
  SetHand(1, {16, 19});
  EXPECT_FALSE(check_eat(1, 18));

  /* 邊張 9（僅 7-8-[9]） */
  SetHand(1, {27, 28});
  EXPECT_TRUE(check_eat(1, 29));
  SetHand(1, {26, 28});
  EXPECT_FALSE(check_eat(1, 29));
}

TEST_F(MahjongRulesTest, CheckEatRejectsHonorsAndCrossSuitBoundaries) {
  turn = 4; /* 下一家為座位 1 */

  /* 字牌（>= 31）與花牌（>= 51）不可吃 */
  SetHand(1, {31, 32, 33, 34, 41, 42, 43});
  EXPECT_FALSE(check_eat(1, 31));
  EXPECT_FALSE(check_eat(1, 32));
  EXPECT_FALSE(check_eat(1, 41));
  EXPECT_FALSE(check_eat(1, 42));
  EXPECT_FALSE(check_eat(1, 51));
  EXPECT_FALSE(check_eat(1, 0));

  /* 跨花色邊界（8萬/9萬 與 1索/2索、8索/9索 與 1筒/2筒）不可吃 */
  SetHand(1, {8, 9, 11, 12, 18, 19, 21, 22});
  EXPECT_FALSE(check_eat(1, 9));  /* 手牌無 7萬，不可用 8,11 或 11,12 */
  EXPECT_FALSE(check_eat(1, 10)); /* 10 非合法數牌 */
  EXPECT_FALSE(check_eat(1, 11)); /* 手牌無 13索，不可用 8,9 或 9,12 */
  EXPECT_FALSE(check_eat(1, 19));
  EXPECT_FALSE(check_eat(1, 20));
  EXPECT_FALSE(check_eat(1, 21));
}

TEST_F(MahjongRulesTest, CheckPongMatchingAndNonMatching) {
  SetHand(1, {1, 5, 5, 12, 31, 31, 41});

  EXPECT_EQ(check_pong(1, 0), 0);
  EXPECT_EQ(check_pong(1, 5), 1);
  EXPECT_EQ(check_pong(1, 31), 1);
  EXPECT_EQ(check_pong(1, 1), 0);
  EXPECT_EQ(check_pong(1, 41), 0);
  EXPECT_EQ(check_pong(1, 9), 0);
}

TEST_F(MahjongRulesTest, CheckKangConcealedAndAddToPong) {
  SetHand(1, {5, 5, 5, 12, 12, 31});
  AddPong(1, 23);

  /* 無效牌 0 */
  EXPECT_EQ(check_kang(1, 0), 0);

  /* 手中暗刻三張 + 第 4 張 -> 1（不論自摸或他家打出） */
  card_owner = 2;
  EXPECT_EQ(check_kang(1, 5), 1);
  card_owner = 1;
  EXPECT_EQ(check_kang(1, 5), 1);

  /* 手中僅有兩張不可槓 */
  EXPECT_EQ(check_kang(1, 12), 0);

  /* 碰牌加槓（明槓）僅於自己摸牌（sit == card_owner）時回傳 2 */
  card_owner = 1;
  EXPECT_EQ(check_kang(1, 23), 2);
  card_owner = 2;
  EXPECT_EQ(check_kang(1, 23), 0);
}

TEST_F(MahjongRulesTest, CheckCardPopulatesAllFlags) {
  turn = 4; /* 座位 1 為下家可吃 */
  card_owner = 4;
  /* 湊齊同時可吃、可碰、可槓、可胡 3 萬的手牌（16 張） */
  SetHand(1, {1, 2, 3, 3, 3, 11, 12, 13, 14, 15, 16, 21, 22, 23, 31, 31});
  check_flag[1][5] = 1; /* 預設殘留旗標應被清除 */

  check_card(1, 3);
  EXPECT_EQ(check_flag[1][1], 1); /* 可吃 1-2-[3] */
  EXPECT_EQ(check_flag[1][2], 1); /* 可碰 3-3 */
  EXPECT_EQ(check_flag[1][3], 1); /* 可槓 3-3-3 */
  EXPECT_EQ(check_flag[1][4], 1); /* 可胡（1-2-3, 3-3-3, 11-12-13, 14-15-16, 21-22-23 + 31-31） */
  EXPECT_EQ(check_flag[1][5], 0);
}

TEST_F(MahjongRulesTest, CheckFlowerAndBeginFlower) {
  mj[0] = 14;
  card_point = 0;
  my_sit = 1;
  SetHand(1, {51, 2, 3});

  EXPECT_EQ(check_begin_flower(1, 2, 1), 0);
  EXPECT_EQ(g_spy.flower_calls, 0);

  EXPECT_EQ(check_begin_flower(1, 51, 0), 1);
  EXPECT_EQ(g_spy.flower_calls, 1);
  EXPECT_EQ(g_spy.last_flower_sit, 1);
  EXPECT_EQ(g_spy.last_flower_card, 51);
  EXPECT_EQ(g_spy.change_card_calls, 1);
  EXPECT_EQ(pool[1].card[0], 14);
  EXPECT_EQ(card_point, 1);

  EXPECT_EQ(check_flower(1, 14), 0);
  EXPECT_EQ(check_flower(1, 58), 1);
  EXPECT_EQ(g_spy.flower_calls, 2);
  EXPECT_EQ(play_mode, GET_CARD);
}

TEST_F(MahjongRulesTest, CompareCheckPriorityMakeBeatsKangPongEat) {
  card_owner = 2;
  turn = 2;
  current_card = 15;
  check_for[3] = 7;    /* EAT */
  check_for[4] = PONG; /* PONG */
  check_for[2] = KANG; /* KANG */
  check_for[1] = MAKE; /* MAKE */
  getting_card = 1;

  compare_check();

  EXPECT_EQ(g_spy.make_calls, 1);
  EXPECT_EQ(g_spy.last_make_sit, 1);
  EXPECT_EQ(g_spy.last_make_card, 15);
  EXPECT_EQ(g_spy.epk_calls, 0);
  EXPECT_EQ(next_player_request, 0);
  EXPECT_EQ(getting_card, 0);
  for (int sit = 1; sit <= 4; ++sit) {
    EXPECT_EQ(check_for[sit], 0);
  }
}

TEST_F(MahjongRulesTest, CompareCheckMultiWinnerRonOrderFromNextTurn) {
  /* 座位 2 放槍，座位 1 與座位 3 皆胡牌 -> 下家座位 3 優先（截胡） */
  card_owner = 2;
  current_card = 22;
  check_for[1] = MAKE;
  check_for[3] = MAKE;
  compare_check();
  EXPECT_EQ(g_spy.make_calls, 1);
  EXPECT_EQ(g_spy.last_make_sit, 3);
  EXPECT_EQ(g_spy.last_make_card, 22);

  /* 座位 4 放槍，座位 2 與座位 1 皆胡牌 -> 下家座位 1 優先 */
  g_spy.Reset();
  card_owner = 4;
  current_card = 8;
  check_for[2] = MAKE;
  check_for[1] = MAKE;
  compare_check();
  EXPECT_EQ(g_spy.make_calls, 1);
  EXPECT_EQ(g_spy.last_make_sit, 1);
  EXPECT_EQ(g_spy.last_make_card, 8);
}

TEST_F(MahjongRulesTest, CompareCheckPriorityKangVariantsBeatsPongAndEat) {
  /* 暗槓（自摸槓：turn == sit 且手牌含 current_card） -> epk 11 */
  SetHand(1, {5, 5, 5});
  turn = 1;
  card_owner = 1;
  current_card = 5;
  check_for[1] = KANG;
  check_for[2] = PONG;
  check_for[3] = 8;
  compare_check();
  EXPECT_EQ(g_spy.epk_calls, 1);
  EXPECT_EQ(g_spy.last_epk_check, 11);
  EXPECT_EQ(turn, 1);
  EXPECT_EQ(card_owner, 1);

  /* 明槓他家打出（turn != sit 且手牌含 current_card） -> epk KANG(3) */
  g_spy.Reset();
  SetHand(1, {5, 5, 5});
  turn = 2;
  card_owner = 2;
  current_card = 5;
  check_for[1] = KANG;
  check_for[3] = PONG;
  compare_check();
  EXPECT_EQ(g_spy.epk_calls, 1);
  EXPECT_EQ(g_spy.last_epk_check, KANG);
  EXPECT_EQ(turn, 1);
  EXPECT_EQ(card_owner, 1);

  /* 碰牌加槓（手牌不含 current_card） -> epk 12 */
  g_spy.Reset();
  SetHand(1, {1, 2, 3});
  turn = 1;
  card_owner = 1;
  current_card = 23;
  check_for[1] = KANG;
  compare_check();
  EXPECT_EQ(g_spy.epk_calls, 1);
  EXPECT_EQ(g_spy.last_epk_check, 12);
}

TEST_F(MahjongRulesTest, CompareCheckPriorityPongBeatsEatAndNoneAdvancesTurn) {
  /* 碰優先於吃 */
  turn = 2;
  card_owner = 2;
  current_card = 12;
  check_for[1] = PONG;
  check_for[3] = 7;
  compare_check();
  EXPECT_EQ(g_spy.epk_calls, 1);
  EXPECT_EQ(g_spy.last_epk_check, PONG);
  EXPECT_EQ(turn, 1);
  EXPECT_EQ(card_owner, 1);
  EXPECT_EQ(next_player_request, 0);

  /* 僅有吃牌（7/8/9） */
  g_spy.Reset();
  turn = 4;
  card_owner = 4;
  current_card = 15;
  check_for[1] = 9;
  compare_check();
  EXPECT_EQ(g_spy.epk_calls, 1);
  EXPECT_EQ(g_spy.last_epk_check, 9);
  EXPECT_EQ(turn, 1);
  EXPECT_EQ(card_owner, 1);

  /* 無任何宣告且非摸牌狀態 -> next_player_request = 1 */
  g_spy.Reset();
  getting_card = 0;
  compare_check();
  EXPECT_EQ(g_spy.make_calls, 0);
  EXPECT_EQ(g_spy.epk_calls, 0);
  EXPECT_EQ(next_player_request, 1);

  /* 無任何宣告但 getting_card == 1 -> 不請求下一家，並重置 getting_card */
  g_spy.Reset();
  getting_card = 1;
  compare_check();
  EXPECT_EQ(next_player_request, 0);
  EXPECT_EQ(getting_card, 0);
}

TEST_F(MahjongRulesTest, CompareCheckRemoteBroadcastsOverSocketPair) {
  /* 透過真實 socketpair 驗證遠端玩家的 MSG_EPK 與廣播封包 */
  int sv_p2[2] = {-1, -1};
  int sv_p3[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_p2), 0);
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_p3), 0);

  player[2].in_table = 1;
  player[2].sockfd = sv_p2[0];
  player[3].in_table = 1;
  player[3].sockfd = sv_p3[0];

  /* 座位 2（遠端玩家 player[2]）宣告碰牌，座位 3 應收到 MSG_SHOW_NEW_CARD */
  turn = 1;
  card_owner = 1;
  current_card = 14;
  check_for[2] = PONG;
  compare_check();

  EXPECT_EQ(g_spy.epk_calls, 0);
  EXPECT_EQ(g_spy.newcard_calls, 1);
  EXPECT_EQ(g_spy.last_newcard_sit, 2);
  EXPECT_EQ(g_spy.last_newcard_type, 2);
  EXPECT_EQ(turn, 2);
  EXPECT_EQ(card_owner, 2);

  int msg_id = 0;
  cJSON* data = nullptr;
  ASSERT_EQ(recv_json(sv_p2[1], &msg_id, &data), 1);
  EXPECT_EQ(msg_id, MSG_EPK);
  ASSERT_NE(data, nullptr);
  EXPECT_EQ(cJSON_GetObjectItem(data, "card")->valueint, PONG);
  cJSON_Delete(data);

  data = nullptr;
  ASSERT_EQ(recv_json(sv_p3[1], &msg_id, &data), 1);
  EXPECT_EQ(msg_id, MSG_SHOW_NEW_CARD);
  ASSERT_NE(data, nullptr);
  EXPECT_EQ(cJSON_GetObjectItem(data, "sit")->valueint, 2);
  EXPECT_EQ(cJSON_GetObjectItem(data, "mode")->valueint, 2);
  cJSON_Delete(data);

  close(sv_p2[0]);
  close(sv_p2[1]);
  close(sv_p3[0]);
  close(sv_p3[1]);
}

TEST_F(MahjongRulesTest, CompareCheckRemoteMakeKangAndEatBroadcasts) {
  int sv_p2[2] = {-1, -1};
  int sv_p3[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_p2), 0);
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sv_p3), 0);

  player[2].in_table = 1;
  player[2].sockfd = sv_p2[0];
  player[3].in_table = 1;
  player[3].sockfd = sv_p3[0];

  /* 1) 遠端胡牌：所有非桌長玩家應依序收到 MSG_POOL_INFO 與 MSG_MAKE */
  card_owner = 1;
  current_card = 19;
  check_for[2] = MAKE;
  compare_check();
  EXPECT_EQ(g_spy.make_calls, 1);
  EXPECT_EQ(g_spy.last_make_sit, 2);

  for (int fd : {sv_p2[1], sv_p3[1]}) {
    int msg_id = 0;
    cJSON* data = nullptr;
    ASSERT_EQ(recv_json(fd, &msg_id, &data), 1);
    EXPECT_EQ(msg_id, MSG_POOL_INFO);
    cJSON_Delete(data);

    data = nullptr;
    ASSERT_EQ(recv_json(fd, &msg_id, &data), 1);
    EXPECT_EQ(msg_id, MSG_MAKE);
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(cJSON_GetObjectItem(data, "user_id")->valueint, 2);
    EXPECT_EQ(cJSON_GetObjectItem(data, "type")->valueint, 19);
    cJSON_Delete(data);
  }

  /* 2) 遠端暗槓（turn == 2 且手牌含 7 萬）：player[2] 收到 EPK(11)，player[3] 收到 SHOW_NEW_CARD(mode=1) */
  g_spy.Reset();
  SetHand(2, {7, 7, 7});
  turn = 2;
  card_owner = 2;
  current_card = 7;
  check_for[2] = KANG;
  compare_check();
  EXPECT_EQ(g_spy.newcard_calls, 1);
  EXPECT_EQ(g_spy.last_newcard_type, 1);

  int msg_id = 0;
  cJSON* data = nullptr;
  ASSERT_EQ(recv_json(sv_p2[1], &msg_id, &data), 1);
  EXPECT_EQ(msg_id, MSG_EPK);
  EXPECT_EQ(cJSON_GetObjectItem(data, "card")->valueint, 11);
  cJSON_Delete(data);

  data = nullptr;
  ASSERT_EQ(recv_json(sv_p3[1], &msg_id, &data), 1);
  EXPECT_EQ(msg_id, MSG_SHOW_NEW_CARD);
  EXPECT_EQ(cJSON_GetObjectItem(data, "sit")->valueint, 2);
  EXPECT_EQ(cJSON_GetObjectItem(data, "mode")->valueint, 1);
  cJSON_Delete(data);

  /* 3) 遠端吃牌（8）：player[2] 收到 EPK(8)，player[3] 收到 SHOW_NEW_CARD(mode=2) */
  g_spy.Reset();
  turn = 1;
  card_owner = 1;
  current_card = 15;
  check_for[2] = 8;
  compare_check();

  data = nullptr;
  ASSERT_EQ(recv_json(sv_p2[1], &msg_id, &data), 1);
  EXPECT_EQ(msg_id, MSG_EPK);
  EXPECT_EQ(cJSON_GetObjectItem(data, "card")->valueint, 8);
  cJSON_Delete(data);

  data = nullptr;
  ASSERT_EQ(recv_json(sv_p3[1], &msg_id, &data), 1);
  EXPECT_EQ(msg_id, MSG_SHOW_NEW_CARD);
  EXPECT_EQ(cJSON_GetObjectItem(data, "sit")->valueint, 2);
  EXPECT_EQ(cJSON_GetObjectItem(data, "mode")->valueint, 2);
  cJSON_Delete(data);

  close(sv_p2[0]);
  close(sv_p2[1]);
  close(sv_p3[0]);
  close(sv_p3[1]);
}

/* ==========================================================================
 * chkmake.c 單元測試：check_make(sit, card, 0) 基本胡牌判定與拆牌組合
 * ========================================================================== */

TEST_F(MahjongRulesTest, CheckMakeValidWinningHands) {
  /* 標準 16 張門清胡牌（5 順子 + 1 雀頭） */
  SetHand(1, NeutralHand16());
  EXPECT_EQ(check_make(1, 29, 0), 1);

  /* 混合刻子與順子（16 張） */
  SetHand(1, {1, 1, 1, 4, 5, 6, 12, 12, 12, 23, 24, 25, 31, 31, 41, 41});
  EXPECT_EQ(check_make(1, 41, 0), 1);

  /* 含副露手牌（2 組副露 -> 10 張手牌 + 1 張胡牌） */
  SetHand(1, {1, 2, 3, 14, 15, 16, 22, 22, 22, 31});
  AddPong(1, 41);
  AddEatMid(1, 5);
  EXPECT_EQ(check_make(1, 31, 0), 1);

  /* 全副露單吊雀頭（5 組副露 -> 1 張手牌 + 1 張胡牌） */
  SetHand(1, {25});
  EXPECT_EQ(check_make(1, 25, 0), 1);
}

TEST_F(MahjongRulesTest, CheckMakeMultipleDecompositionChoices) {
  /* 1,1,1, 2,2,2, 3,3,3 萬可拆為三刻子或三順子（一杯口 vs 三暗刻/碰碰胡） */
  SetHand(1, {1, 1, 1, 2, 2, 2, 3, 3, 3, 15, 15, 15, 25, 25, 25, 41});
  card_owner = 1; /* 自摸 */
  ASSERT_EQ(check_make(1, 41, 1), 1);
  EXPECT_GT(comb_num, 1);

  /* 最高台數組合應選取全刻子（五暗刻 8 台 + 門清自摸 3 台 = 11 台） */
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[45], 8);
  EXPECT_EQ(card_comb[best].tai_score[32], 3);
}

TEST_F(MahjongRulesTest, CheckMakeInvalidNonWinningHands) {
  /* 無雀頭（14 張 + 1 張 = 15 張，恰為 5 組面子） */
  SetHand(1, {1, 2, 3, 4, 5, 6, 11, 12, 13, 21, 22, 23, 31, 31});
  EXPECT_EQ(check_make(1, 31, 0), 0);

  /* 兩個雀頭（總計 16 張，多一個對子少一組面子） */
  SetHand(1, {1, 2, 3, 4, 5, 6, 11, 12, 13, 21, 22, 23, 31, 31, 41});
  EXPECT_EQ(check_make(1, 41, 0), 0);

  /* 斷裂順子（1-2-4 非順子） */
  SetHand(1, {1, 2, 4, 12, 13, 14, 15, 16, 17, 24, 25, 26, 27, 28, 31, 31});
  EXPECT_EQ(check_make(1, 29, 0), 0);

  /* 錯誤張數（15 張 + 1 張 = 16 張） */
  SetHand(1, {1, 2, 3, 12, 13, 14, 15, 16, 17, 24, 25, 26, 27, 31, 31});
  EXPECT_EQ(check_make(1, 29, 0), 0);

  /* 字牌不可組成順子（31-32-33 或 41-42-43） */
  SetHand(1, {1, 2, 3, 4, 5, 6, 11, 12, 13, 21, 22, 23, 31, 32, 41, 41});
  EXPECT_EQ(check_make(1, 33, 0), 0);

  SetHand(1, {1, 2, 3, 4, 5, 6, 11, 12, 13, 21, 22, 23, 41, 42, 31, 31});
  EXPECT_EQ(check_make(1, 43, 0), 0);
}

/* ==========================================================================
 * chkmake.c 單元測試：完整台數規則驗證（check_make(sit, card, 1)）
 * ========================================================================== */

TEST_F(MahjongRulesTest, TaiDealerMenqingSelfDrawAndMenqingSelfDraw) {
  /* 莊家(0) + 門清(1)（他家放槍） */
  info.dealer = 1;
  card_owner = 2;
  SetHand(1, NeutralHand16());
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[0], 1);
  EXPECT_EQ(card_comb[best].tai_score[1], 1);
  EXPECT_EQ(card_comb[best].tai_score[2], 0);
  EXPECT_EQ(card_comb[best].tai_score[32], 0);

  /* 門清自摸(32) 應為 3 台，且歸零 門清(1) 與 自摸(2) */
  card_owner = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[0], 1);
  EXPECT_EQ(card_comb[best].tai_score[1], 0);
  EXPECT_EQ(card_comb[best].tai_score[2], 0);
  EXPECT_EQ(card_comb[best].tai_score[32], 3);

  /* 有副露時自摸：僅計 自摸(2)=1，不計 門清(1) 與 門清自摸(32) */
  info.dealer = 2;
  card_owner = 1;
  SetHand(1, {12, 13, 14, 15, 16, 17, 24, 25, 26, 27, 28, 31, 31});
  AddEatLow(1, 1);
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[0], 0);
  EXPECT_EQ(card_comb[best].tai_score[1], 0);
  EXPECT_EQ(card_comb[best].tai_score[2], 1);
  EXPECT_EQ(card_comb[best].tai_score[32], 0);
}

TEST_F(MahjongRulesTest, TaiAllSimplesDuanYaoJiu) {
  /* 斷么九(3)：全部為 2~8 數牌 */
  SetHand(1, {2, 3, 4, 5, 6, 7, 12, 13, 14, 23, 24, 25, 26, 27, 15, 15});
  ASSERT_EQ(check_make(1, 28, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[3], 1);

  /* 副露含 1 萬時不可計斷么九 */
  SetHand(1, {5, 6, 7, 12, 13, 14, 23, 24, 25, 26, 27, 15, 15});
  AddEatLow(1, 1);
  ASSERT_EQ(check_make(1, 28, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[3], 0);
}

TEST_F(MahjongRulesTest, TaiPureDoubleAndTwicePureDoubleSequence) {
  /* 一杯口(4)：門清且恰有一對相同順子（2-3-4 萬 x2） */
  SetHand(1, {2, 2, 3, 3, 4, 4, 12, 13, 14, 24, 25, 26, 27, 28, 31, 31});
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[4], 1);
  EXPECT_EQ(card_comb[best].tai_score[28], 0);

  /* 非門清不可計一杯口 */
  SetHand(1, {2, 2, 3, 3, 4, 4, 12, 13, 14, 27, 28, 31, 31});
  AddEatMid(1, 24);
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[4], 0);
  EXPECT_EQ(card_comb[best].tai_score[28], 0);

  /* 二杯口(28)：門清且兩組不同重複順子（2-3-4 萬 x2 與 14-15-16 索 x2） */
  pool[1].out_card_index = 0;
  SetHand(1, {2, 2, 3, 3, 4, 4, 14, 14, 15, 15, 16, 16, 27, 28, 31, 31});
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[4], 0);
  EXPECT_EQ(card_comb[best].tai_score[28], 2);
}

TEST_F(MahjongRulesTest, TaiKangFlowerAndSeaRiverBottom) {
  SetHand(1, NeutralHand16());

  /* 槓上開花(5) + 海底摸月(6)（144 - 128 == 16 且自摸） */
  in_kang = 1;
  card_point = 128;
  card_owner = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[5], 1);
  EXPECT_EQ(card_comb[best].tai_score[6], 1);
  EXPECT_EQ(card_comb[best].tai_score[7], 0);

  /* 河底撈魚(7)（144 - 128 == 16 且他家放槍） */
  in_kang = 0;
  card_owner = 2;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[5], 0);
  EXPECT_EQ(card_comb[best].tai_score[6], 0);
  EXPECT_EQ(card_comb[best].tai_score[7], 1);
}

TEST_F(MahjongRulesTest, TaiRoundSeatAndDoubleWinds) {
  /* 測試東(31)/南(32)/西(33)/北(34) 的單風(9~12) 與雙風(17~20) */
  for (int w = 1; w <= 4; ++w) {
    int wind_card = 30 + w;
    int single_idx = 8 + w;  /* 9..12 */
    int double_idx = 16 + w; /* 17..20 */

    SetHand(1, {1, 2, 3, 12, 13, 14, 15, 16, 17, 24, 25, 26, wind_card,
                wind_card, 27, 27});

    /* 僅圈風符合 -> 單風 1 台 */
    info.wind = w;
    pool[1].door_wind = static_cast<char>((w % 4) + 1);
    ASSERT_EQ(check_make(1, wind_card, 1), 1);
    int best = BestCombIndex();
    EXPECT_EQ(card_comb[best].tai_score[single_idx], 1);
    EXPECT_EQ(card_comb[best].tai_score[double_idx], 0);

    /* 僅門風符合 -> 單風 1 台 */
    info.wind = (w % 4) + 1;
    pool[1].door_wind = static_cast<char>(w);
    ASSERT_EQ(check_make(1, wind_card, 1), 1);
    best = BestCombIndex();
    EXPECT_EQ(card_comb[best].tai_score[single_idx], 1);
    EXPECT_EQ(card_comb[best].tai_score[double_idx], 0);

    /* 圈風與門風皆符合 -> 雙風 2 台且歸零單風 */
    info.wind = w;
    pool[1].door_wind = static_cast<char>(w);
    ASSERT_EQ(check_make(1, wind_card, 1), 1);
    best = BestCombIndex();
    EXPECT_EQ(card_comb[best].tai_score[single_idx], 0);
    EXPECT_EQ(card_comb[best].tai_score[double_idx], 2);
  }
}

TEST_F(MahjongRulesTest, TaiDragonsRedWhiteGreen) {
  /* 紅中(13)、白板(14)、青發(15) 個別驗證 */
  const int dragons[3] = {41, 42, 43};
  const int tai_ids[3] = {13, 14, 15};

  for (int i = 0; i < 3; ++i) {
    SetHand(1, {1, 2, 3, 12, 13, 14, 15, 16, 17, 24, 25, 26, dragons[i],
                dragons[i], 28, 28});
    ASSERT_EQ(check_make(1, dragons[i], 1), 1);
    int best = BestCombIndex();
    EXPECT_EQ(card_comb[best].tai_score[tai_ids[i]], 1);
  }
}

TEST_F(MahjongRulesTest, TaiFlowersAndFlowerSets) {
  SetHand(1, NeutralHand16());
  pool[1].door_wind = 2; /* 南家對應 flower[1]（夏）與 flower[5]（蘭） */

  /* 非正花：不計分 */
  pool[1].flower[0] = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[16], 0);

  /* 兩張正花：花牌 2 台 */
  pool[1].flower[1] = 1;
  pool[1].flower[5] = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[16], 2);

  /* 春夏秋冬(21)：2 台，且從花牌(16)扣除該組正花 1 台（剩蘭 1 台） */
  pool[1].flower[2] = 1;
  pool[1].flower[3] = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[21], 2);
  EXPECT_EQ(card_comb[best].tai_score[22], 0);
  EXPECT_EQ(card_comb[best].tai_score[16], 1);

  /* 再補齊梅蘭菊竹(22)：2 台，且花牌(16) 再扣 1 台為 0 */
  pool[1].flower[4] = 1;
  pool[1].flower[6] = 1;
  pool[1].flower[7] = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[21], 2);
  EXPECT_EQ(card_comb[best].tai_score[22], 2);
  EXPECT_EQ(card_comb[best].tai_score[16], 0);
}

TEST_F(MahjongRulesTest, TaiAllClaimedQuanQiuRen) {
  /* 全求人(23)：5 組副露、單吊 1 張手牌且他家放槍 -> 2 台 */
  SetHand(1, {25});
  AddEatLow(1, 1);
  AddEatMid(1, 12);
  AddEatHigh(1, 21);
  AddPong(1, 15);
  AddPong(1, 28);

  card_owner = 2;
  ASSERT_EQ(check_make(1, 25, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[23], 2);

  /* 自摸不計全求人 */
  card_owner = 1;
  ASSERT_EQ(check_make(1, 25, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[23], 0);
}

TEST_F(MahjongRulesTest, TaiPingHuPositiveAndNegativeCases) {
  /* 有效平胡(24)：無花、全順子、非字牌雀頭、兩面聽（24/27 筒）、非自摸 */
  turn = 1;
  card_owner = 2;
  SetHand(1, {1, 2, 3, 4, 5, 6, 12, 13, 14, 22, 23, 24, 25, 26, 15, 15});

  /* 低側胡 24 筒（24 + 3 = 27 亦胡） */
  ASSERT_EQ(check_make(1, 24, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 2);

  /* 高側胡 27 筒（27 - 3 = 24 亦胡） */
  ASSERT_EQ(check_make(1, 27, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 2);

  /* 負例 1：有花牌 */
  pool[1].flower[2] = 1;
  ASSERT_EQ(check_make(1, 24, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 0);
  pool[1].flower[2] = 0;

  /* 負例 2：turn == card_owner（自摸狀態） */
  turn = 2;
  card_owner = 2;
  ASSERT_EQ(check_make(1, 24, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 0);
  turn = 1;

  /* 負例 3：嵌張單聽（25, 27 等 26，非兩面聽） */
  SetHand(1, {1, 2, 3, 4, 5, 6, 12, 13, 14, 22, 23, 24, 25, 27, 15, 15});
  ASSERT_EQ(check_make(1, 26, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 0);

  /* 負例 4：單吊雀頭 */
  SetHand(1, {1, 2, 3, 4, 5, 6, 12, 13, 14, 22, 23, 24, 25, 26, 27, 15});
  ASSERT_EQ(check_make(1, 15, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 0);

  /* 負例 5：字牌當雀頭 */
  SetHand(1, {1, 2, 3, 4, 5, 6, 12, 13, 14, 22, 23, 24, 25, 26, 31, 31});
  ASSERT_EQ(check_make(1, 24, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 0);

  /* 負例 6：含碰牌副露 */
  SetHand(1, {4, 5, 6, 12, 13, 14, 22, 23, 24, 25, 26, 15, 15});
  AddPong(1, 8);
  ASSERT_EQ(check_make(1, 24, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[24], 0);
}

TEST_F(MahjongRulesTest, TaiMixedAndPureOutsideHand) {
  /* 混全帶么(25) 門清：2 台 */
  SetHand(1, {1, 2, 3, 7, 8, 9, 11, 12, 13, 27, 28, 31, 31, 31, 41, 41});
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[25], 2);
  EXPECT_EQ(card_comb[best].tai_score[35], 0);

  /* 混全帶么(25) 有副露：降為 1 台 */
  SetHand(1, {7, 8, 9, 11, 12, 13, 27, 28, 31, 31, 31, 41, 41});
  AddEatLow(1, 1);
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[25], 1);
  EXPECT_EQ(card_comb[best].tai_score[35], 0);

  /* 純全帶么(35)：4 台，並歸零 混全帶么(25) */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 2, 3, 7, 8, 9, 11, 12, 13, 17, 18, 19, 27, 28, 21, 21});
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[35], 4);
  EXPECT_EQ(card_comb[best].tai_score[25], 0);
}

TEST_F(MahjongRulesTest, TaiThreeColoredStraightsAndPureStraight) {
  /* 三色同順(26) 門清（2-3-4 萬/索/筒）：2 台 */
  SetHand(1, {2, 3, 4, 12, 13, 14, 22, 23, 24, 16, 17, 18, 27, 28, 31, 31});
  ASSERT_EQ(check_make(1, 29, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[26], 2);

  /* 三色同順(26) 含副露吃牌（型態 7/8/9 皆支援）：降為 1 台 */
  SetHand(1, {16, 17, 18, 27, 28, 31, 31});
  AddEatLow(1, 2);
  AddEatMid(1, 12);
  AddEatHigh(1, 22);
  ASSERT_EQ(check_make(1, 29, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[26], 1);

  /* 一條龍(27) 門清（1~9 萬）：2 台 */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 13, 14, 24, 25, 31, 31});
  ASSERT_EQ(check_make(1, 26, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[27], 2);

  /* 一條龍(27) 含副露（1~9 筒）：降為 1 台 */
  SetHand(1, {24, 25, 26, 27, 28, 29, 12, 13, 14, 15, 16, 31, 31});
  AddEatLow(1, 21);
  ASSERT_EQ(check_make(1, 17, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[27], 1);
}

TEST_F(MahjongRulesTest, TaiConcealedTripletsThreeFourFive) {
  /* 三暗刻(29) = 2 台（含 1 組暗槓 11 + 2 組手牌暗刻；胡牌為順子不影響暗刻） */
  SetHand(1, {2, 2, 2, 15, 15, 15, 21, 22, 23, 27, 28, 31, 31});
  AddKang(1, 11, 8); /* 暗槓計入暗刻 */
  card_owner = 2;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[29], 2);
  EXPECT_EQ(card_comb[best].tai_score[38], 0);
  EXPECT_EQ(card_comb[best].tai_score[45], 0);

  /* 四暗刻(38) = 6 台（榮胡第 4 刻不計為暗刻，自摸則計為四暗刻） */
  pool[1].out_card_index = 0;
  SetHand(1, {2, 2, 2, 5, 5, 5, 15, 15, 15, 22, 22, 24, 25, 26, 31, 31});
  card_owner = 2; /* 榮胡 22 -> 僅三暗刻 */
  ASSERT_EQ(check_make(1, 22, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[29], 2);
  EXPECT_EQ(card_comb[best].tai_score[38], 0);

  card_owner = 1; /* 自摸 22 -> 四暗刻 */
  ASSERT_EQ(check_make(1, 22, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[29], 0);
  EXPECT_EQ(card_comb[best].tai_score[38], 6);

  /* 五暗刻(45) = 8 台，並歸零 碰碰胡(33) */
  SetHand(1, {2, 2, 2, 5, 5, 5, 15, 15, 15, 22, 22, 22, 28, 28, 28, 31});
  card_owner = 1;
  ASSERT_EQ(check_make(1, 31, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[45], 8);
  EXPECT_EQ(card_comb[best].tai_score[33], 0);
}

TEST_F(MahjongRulesTest, TaiThreeAndFourKangs) {
  /* 三槓子(30) = 2 台（混合明槓 3、暗槓 11、加槓 12） */
  SetHand(1, {2, 3, 4, 15, 16, 28, 28});
  AddKang(1, 3, 8);
  AddKang(1, 11, 12);
  AddKang(1, 12, 24);
  ASSERT_EQ(check_make(1, 17, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[30], 2);
  EXPECT_EQ(card_comb[best].tai_score[39], 0);

  /* 四槓子(39) = 6 台 */
  SetHand(1, {2, 3, 28, 28});
  AddKang(1, 3, 19);
  ASSERT_EQ(check_make(1, 4, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[30], 0);
  EXPECT_EQ(card_comb[best].tai_score[39], 6);
}

TEST_F(MahjongRulesTest, TaiThreeColoredTripletsAndAllTriplets) {
  /* 三色同刻(31) = 2 台（5 萬 / 5 索 / 5 筒刻子）+ 碰碰胡(33) = 4 台 */
  SetHand(1, {5, 5, 5, 15, 15, 15, 28, 28, 28, 31});
  AddPong(1, 25);
  AddPong(1, 12);
  card_owner = 2;
  ASSERT_EQ(check_make(1, 31, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[31], 2);
  EXPECT_EQ(card_comb[best].tai_score[33], 4);
}

TEST_F(MahjongRulesTest, TaiHalfFlushAndFullFlush) {
  /* 混一色(34) = 4 台（萬子 + 字牌） */
  SetHand(1, {1, 2, 3, 4, 5, 6, 7, 8, 9, 2, 3, 4, 31, 31, 41, 41});
  ASSERT_EQ(check_make(1, 31, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[34], 4);
  EXPECT_EQ(card_comb[best].tai_score[42], 0);

  /* 混一色(34) 邊界情境：手牌全字牌，數牌僅存在於副露 */
  SetHand(1, {31, 31, 31, 32, 32, 32, 41});
  AddEatLow(1, 11);
  AddEatMid(1, 14);
  AddPong(1, 18);
  ASSERT_EQ(check_make(1, 41, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[34], 4);
  EXPECT_EQ(card_comb[best].tai_score[42], 0);

  /* 清一色(42) = 8 台，並歸零 混一色(34) */
  pool[1].out_card_index = 0;
  SetHand(1, {11, 12, 13, 14, 15, 16, 17, 18, 19, 12, 13, 14, 15, 16, 18, 18});
  ASSERT_EQ(check_make(1, 17, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[42], 8);
  EXPECT_EQ(card_comb[best].tai_score[34], 0);
}

TEST_F(MahjongRulesTest, TaiAllTerminalsAndHonorsIncludingExposedHonors) {
  /* 混老頭(36) = 4 台（含副露字牌碰牌！），歸零 混全帶么(25) 與 碰碰胡(33) */
  SetHand(1, {1, 1, 1, 9, 9, 9, 11, 11, 11, 19});
  AddPong(1, 31); /* 副露字牌（東風）不應導致混老頭失敗 */
  AddPong(1, 41); /* 副露字牌（紅中） */
  ASSERT_EQ(check_make(1, 19, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[36], 4);
  EXPECT_EQ(card_comb[best].tai_score[25], 0);
  EXPECT_EQ(card_comb[best].tai_score[33], 0);
  EXPECT_EQ(card_comb[best].tai_score[46], 0);

  /* 清老頭(46) = 8 台，歸零 碰碰胡(33)、純全帶么(35)、混老頭(36) */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 1, 1, 9, 9, 9, 11, 11, 11, 29});
  AddPong(1, 19);
  AddPong(1, 21);
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[46], 8);
  EXPECT_EQ(card_comb[best].tai_score[33], 0);
  EXPECT_EQ(card_comb[best].tai_score[35], 0);
  EXPECT_EQ(card_comb[best].tai_score[36], 0);
}

TEST_F(MahjongRulesTest, TaiLittleAndBigThreeDragons) {
  /* 小三元(37) = 4 台（2 刻 + 1 對三元牌），歸零 13/14/15 */
  SetHand(1, {1, 2, 3, 12, 13, 14, 24, 25, 41, 41, 41, 42, 42, 42, 43, 43});
  ASSERT_EQ(check_make(1, 26, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[37], 4);
  EXPECT_EQ(card_comb[best].tai_score[40], 0);
  EXPECT_EQ(card_comb[best].tai_score[13], 0);
  EXPECT_EQ(card_comb[best].tai_score[14], 0);
  EXPECT_EQ(card_comb[best].tai_score[15], 0);

  /* 大三元(40) = 8 台（3 刻三元牌），歸零 13/14/15 與 小三元(37) */
  SetHand(1, {1, 2, 3, 12, 13, 41, 41, 41, 42, 42, 42, 43, 43, 43, 25, 25});
  ASSERT_EQ(check_make(1, 14, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[40], 8);
  EXPECT_EQ(card_comb[best].tai_score[37], 0);
  EXPECT_EQ(card_comb[best].tai_score[13], 0);
  EXPECT_EQ(card_comb[best].tai_score[14], 0);
  EXPECT_EQ(card_comb[best].tai_score[15], 0);
}

TEST_F(MahjongRulesTest, TaiLittleAndBigFourWinds) {
  info.wind = EAST;
  pool[1].door_wind = EAST;

  /* 小四喜(41) = 8 台（3 刻風牌 + 1 對風牌），歸零 9~12 與 17~20 */
  SetHand(1, {1, 2, 3, 14, 15, 31, 31, 31, 32, 32, 32, 33, 33, 33, 34, 34});
  ASSERT_EQ(check_make(1, 16, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[41], 8);
  EXPECT_EQ(card_comb[best].tai_score[47], 0);
  for (int idx = 9; idx <= 12; ++idx) {
    EXPECT_EQ(card_comb[best].tai_score[idx], 0);
  }
  for (int idx = 17; idx <= 20; ++idx) {
    EXPECT_EQ(card_comb[best].tai_score[idx], 0);
  }

  /* 大四喜(47) = 16 台（4 刻風牌），歸零 9~12、17~20 與 小四喜(41) */
  SetHand(1, {1, 2, 31, 31, 31, 32, 32, 32, 33, 33, 33, 34, 34, 34, 25, 25});
  ASSERT_EQ(check_make(1, 3, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[47], 16);
  EXPECT_EQ(card_comb[best].tai_score[41], 0);
  for (int idx = 9; idx <= 12; ++idx) {
    EXPECT_EQ(card_comb[best].tai_score[idx], 0);
  }
  for (int idx = 17; idx <= 20; ++idx) {
    EXPECT_EQ(card_comb[best].tai_score[idx], 0);
  }
}

TEST_F(MahjongRulesTest, TaiAllHonorsZiYiSe) {
  /* 字一色(43) = 8 台，歸零 碰碰胡(33)，且不應誤判 混一色(34)/混全帶么(25)/混老頭(36) */
  SetHand(1, {31, 31, 31, 32, 32, 32, 33, 33, 33, 42});
  AddPong(1, 41);
  AddPong(1, 43);
  ASSERT_EQ(check_make(1, 42, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[43], 8);
  EXPECT_EQ(card_comb[best].tai_score[33], 0);
  EXPECT_EQ(card_comb[best].tai_score[34], 0);
  EXPECT_EQ(card_comb[best].tai_score[25], 0);
  EXPECT_EQ(card_comb[best].tai_score[36], 0);
}

TEST_F(MahjongRulesTest, TaiHeavenEarthHumanWinAndConsecutiveDealer) {
  SetHand(1, NeutralHand16());
  pool[1].first_round = 1;

  /* 天胡(49) = 16 台（莊家第一輪） + 連莊(52) = 2 * cont_dealer */
  info.dealer = 1;
  info.cont_dealer = 3;
  card_owner = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[49], 16);
  EXPECT_EQ(card_comb[best].tai_score[50], 0);
  EXPECT_EQ(card_comb[best].tai_score[51], 0);
  EXPECT_EQ(card_comb[best].tai_score[52], 6);

  /* 地胡(50) = 16 台（閒家第一輪自摸），閒家不計連莊 */
  info.dealer = 2;
  info.cont_dealer = 3;
  card_owner = 1;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[49], 0);
  EXPECT_EQ(card_comb[best].tai_score[50], 16);
  EXPECT_EQ(card_comb[best].tai_score[51], 0);
  EXPECT_EQ(card_comb[best].tai_score[52], 0);

  /* 人胡(51) = 16 台（閒家第一輪榮胡） */
  card_owner = 2;
  ASSERT_EQ(check_make(1, 29, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[49], 0);
  EXPECT_EQ(card_comb[best].tai_score[50], 0);
  EXPECT_EQ(card_comb[best].tai_score[51], 16);
}

TEST_F(MahjongRulesTest, NegativeBranchesAndExposedMeldEdgeCases) {
  /* valid_type 輔助函式檢查 */
  EXPECT_EQ(valid_type(0), 0);
  EXPECT_EQ(valid_type(1), 1);
  EXPECT_EQ(valid_type(2), 1);
  EXPECT_EQ(valid_type(3), 1);
  EXPECT_EQ(valid_type(4), 0);

  /* 混全帶么(25) 負例：副露含中張順子（4-5-6 萬）應失敗 */
  SetHand(1, {1, 2, 3, 7, 8, 9, 11, 12, 13, 31, 31, 31, 41});
  AddEatMid(1, 4);
  ASSERT_EQ(check_make(1, 41, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[25], 0);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[35], 0);

  /* 純全帶么(35) 負例：副露含字牌碰牌應退回混全帶么(25)，不可計純全帶么 */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 2, 3, 7, 8, 9, 11, 12, 13, 27, 28, 21, 21});
  AddPong(1, 31);
  ASSERT_EQ(check_make(1, 29, 1), 1);
  int best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[25], 1);
  EXPECT_EQ(card_comb[best].tai_score[35], 0);

  /* 混老頭(36) 負例：副露含 1-2-3 順子（含中張 2, 3）應失敗 */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 1, 1, 9, 9, 9, 11, 11, 11, 31, 31, 31, 41});
  AddEatLow(1, 1);
  ASSERT_EQ(check_make(1, 41, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[36], 0);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[33], 0);

  /* 混一色(34) / 清一色(42) 負例：副露混入第二花色 */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 2, 3, 4, 5, 6, 7, 8, 9, 2, 3, 5, 5});
  AddPong(1, 12);
  ASSERT_EQ(check_make(1, 4, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[34], 0);
  EXPECT_EQ(card_comb[best].tai_score[42], 0);

  /* 清一色(42) 負例：手牌全萬但副露含字牌 -> 應為混一色(34) 而非清一色(42) */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 2, 3, 4, 5, 6, 7, 8, 9, 2, 3, 5, 5});
  AddPong(1, 41);
  ASSERT_EQ(check_make(1, 4, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[34], 4);
  EXPECT_EQ(card_comb[best].tai_score[42], 0);

  /* 字一色(43) 負例：手牌全字牌但副露含數牌 -> 不可計字一色 */
  pool[1].out_card_index = 0;
  SetHand(1, {31, 31, 31, 32, 32, 32, 33, 33, 33, 41, 41, 41, 42});
  AddPong(1, 1);
  ASSERT_EQ(check_make(1, 42, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[43], 0);

  /* 清老頭(46) 負例：副露含字牌 -> 應為混老頭(36) 而非清老頭(46) */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 1, 1, 9, 9, 9, 11, 11, 11, 19, 19, 19, 21});
  AddPong(1, 31);
  ASSERT_EQ(check_make(1, 21, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[36], 4);
  EXPECT_EQ(card_comb[best].tai_score[46], 0);

  /* 三色同刻(31) 全副露路徑（由 out_card 迴圈偵測） */
  pool[1].out_card_index = 0;
  SetHand(1, {1, 2, 3, 14, 15, 28, 28});
  AddPong(1, 7);
  AddPong(1, 17);
  AddKang(1, 3, 27);
  ASSERT_EQ(check_make(1, 16, 1), 1);
  EXPECT_EQ(card_comb[BestCombIndex()].tai_score[31], 2);

  /* 一條龍(27) 索子門清驗證（11~19 索） */
  pool[1].out_card_index = 0;
  SetHand(1, {11, 12, 13, 14, 15, 16, 17, 18, 19, 2, 3, 4, 24, 25, 31, 31});
  ASSERT_EQ(check_make(1, 26, 1), 1);
  best = BestCombIndex();
  EXPECT_EQ(card_comb[best].tai_score[27], 2);
  EXPECT_EQ(card_comb[best].tai_sum, 3); /* 門清(1) + 一條龍(2) */
}
