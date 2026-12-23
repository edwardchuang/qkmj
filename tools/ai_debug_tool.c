#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 跨平台引入 cJSON 標頭檔 */
#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif

#include "ai_client.h"
#include "qkmj.h"

/* 終端機輸出顏色代碼 */
#define CLR_RESET   "\x1b[0m"
#define CLR_HEADER  "\x1b[1;34m"
#define CLR_INFO    "\x1b[1;36m"
#define CLR_SUCCESS "\x1b[1;32m"
#define CLR_WARN    "\x1b[1;33m"
#define CLR_ERROR   "\x1b[1;31m"
#define CLR_JSON    "\x1b[0;37m"

/* 格式化列印 JSON 字串 */
static void print_json(const char* label, const char* json_str) {
  if (!json_str) {
    return;
  }
  cJSON* root = cJSON_Parse(json_str);
  if (root) {
    char* rendered = cJSON_Print(root);
    if (rendered) {
      printf("%s%s:%s\n%s%s%s\n", CLR_INFO, label, CLR_RESET, CLR_JSON,
             rendered, CLR_RESET);
      free(rendered);
    }
    cJSON_Delete(root);
  } else {
    printf("%s%s (Raw):%s %s\n", CLR_INFO, label, CLR_RESET, json_str);
  }
}

/* 顯示 AI 決策結果方框 */
static void print_decision(ai_decision_t d) {
  static const char* actions[] = {"NONE", "DISCARD", "EAT", "PONG",
                                  "KANG", "WIN",     "PASS"};
  const int action_count = (int)(sizeof(actions) / sizeof(actions[0]));
  const int action_idx = (int)d.action;
  const char* action_name =
      (action_idx >= 0 && action_idx < action_count) ? actions[action_idx]
                                                     : "UNKNOWN";
  const char* box_color =
      (d.action == AI_ACTION_NONE || d.action == AI_ACTION_PASS) ? CLR_WARN
                                                                 : CLR_SUCCESS;

  printf("\n%s╔══════════════════════════════════════╗%s\n", box_color,
         CLR_RESET);
  printf("%s║             AI DECISION              ║%s\n", box_color, CLR_RESET);
  printf("%s╠══════════════════════════════════════╣%s\n", box_color, CLR_RESET);
  printf("%s║  %-10s : %-20s ║%s\n", box_color, "ACTION", action_name,
         CLR_RESET);
  printf("%s║  %-10s : %-20d ║%s\n", box_color, "CARD", d.card, CLR_RESET);
  if (d.action == AI_ACTION_EAT) {
    char meld[24];
    snprintf(meld, sizeof(meld), "[%d, %d]", d.meld_cards[0], d.meld_cards[1]);
    printf("%s║  %-10s : %-20s ║%s\n", box_color, "MELD", meld, CLR_RESET);
  }
  printf("%s╚══════════════════════════════════════╝%s\n\n", box_color,
         CLR_RESET);
}

/* 初始化模擬牌桌狀態（台灣 16 張麻將四家完整座位與手牌） */
static void init_debug_table_state(void) {
  static const char* kSeatNames[5] = {NULL, "DebugUser", "Opponent_S",
                                      "Opponent_W", "Opponent_N"};
  /* 合法 16 張手牌：一二三萬、五六七萬、一二三索、二筒對、四五筒、東風對、紅中 */
  static const int kSampleHand[16] = {1,  2,  3,  5,  6,  7,  11, 12,
                                      13, 22, 22, 24, 25, 31, 31, 41};

  memset(player, 0, sizeof(player));
  memset(pool, 0, sizeof(pool));
  memset(&info, 0, sizeof(info));
  memset(table, 0, sizeof(table));
  memset(check_flag, 0, sizeof(check_flag));

  snprintf((char*)my_name, sizeof(my_name), "%s", kSeatNames[EAST]);
  my_sit = EAST;
  turn = EAST;
  card_point = 50;
  info.wind = EAST;   /* 東風圈（1-indexed，對應 mjdef.h EAST=1） */
  info.dealer = EAST; /* 東家作莊 */

  /* 建立四家座位與基本資訊 */
  for (int seat = 1; seat <= 4; seat++) {
    table[seat] = seat;
    snprintf(player[seat].name, sizeof(player[seat].name), "%s",
             kSeatNames[seat]);
    player[seat].money = DEFAULT_MONEY;
    player[seat].sit = seat;
    player[seat].in_table = 1;
    if (seat != my_sit) {
      pool[seat].num = 16;
    }
  }

  /* 設定自家 16 張示範手牌 */
  pool[my_sit].num = 16;
  for (int i = 0; i < 16; i++) {
    pool[my_sit].card[i] = (char)kSampleHand[i];
  }
}

int main(int argc, char** argv) {
  printf("%s==========================================%s\n", CLR_HEADER,
         CLR_RESET);
  printf("%s           QKMJ AI LIVE DEBUGGER          %s\n", CLR_HEADER,
         CLR_RESET);
  printf("%s==========================================%s\n\n", CLR_HEADER,
         CLR_RESET);

  init_debug_table_state();

  /* 初始化 AI 客戶端 */
  ai_init();

  ai_phase_t phase = AI_PHASE_DISCARD;
  int test_card = 25; /* 五筒 (5 Tong) */
  int from_seat = 0;

  if (argc > 1) {
    if (strcmp(argv[1], "claim") == 0) {
      phase = AI_PHASE_CLAIM;
      from_seat = 2;
      printf("%sMode:%s CLAIM (from seat 2, card %d)\n", CLR_INFO, CLR_RESET,
             test_card);
    } else {
      test_card = atoi(argv[1]);
      printf("%sMode:%s DISCARD (drew card %d)\n", CLR_INFO, CLR_RESET,
             test_card);
    }
  } else {
    printf("%sMode:%s DISCARD (default, drew card %d)\n", CLR_INFO, CLR_RESET,
           test_card);
  }

  /* 先序列化並顯示即將送出的牌局狀態 */
  char* state_json = ai_serialize_state(phase, test_card, from_seat);
  print_json("Serialized State", state_json);
  free(state_json);

  printf("\n%sEnabling AI and Registering Session...%s\n", CLR_INFO,
         CLR_RESET);
  ai_set_enabled(1);

  if (!ai_is_enabled()) {
    printf("%s[ERROR] Failed to enable AI session.%s\n", CLR_ERROR, CLR_RESET);
    ai_cleanup();
    return 1;
  }

  printf("\n%sSending Decision Request...%s\n", CLR_INFO, CLR_RESET);
  ai_decision_t decision = ai_get_decision(phase, test_card, from_seat);

  print_decision(decision);

  ai_cleanup();
  return 0;
}
