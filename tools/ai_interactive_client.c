#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <ctype.h>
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
#define CLR_PROMPT  "\x1b[1;32m"
#define CLR_INFO    "\x1b[1;36m"
#define CLR_SUCCESS "\x1b[1;32m"
#define CLR_WARN    "\x1b[1;33m"
#define CLR_ERROR   "\x1b[1;31m"
#define CLR_JSON    "\x1b[0;37m"

/* 供 'run' 捷徑指令沿用的最近一次狀態上下文 */
static char last_phase[16] = "";
static int last_card = -1;
static int last_from = 0;

/* 檢查座位編號是否在合法範圍 (1..4) */
static int is_valid_seat(int seat) {
  return seat >= 1 && seat <= 4;
}

/* 安全複製字串至固定大小緩衝區，確保以 NUL 結尾 */
static void copy_str(char* dst, size_t dst_size, const char* src) {
  if (!dst || dst_size == 0) {
    return;
  }
  if (!src) {
    dst[0] = '\0';
    return;
  }
  size_t len = strnlen(src, dst_size - 1);
  if (len > 0) {
    memmove(dst, src, len);
  }
  dst[len] = '\0';
}

/* 初始化全域模擬牌局狀態 */
void init_mock_state(void) {
  memset(player, 0, sizeof(player));
  memset(pool, 0, sizeof(pool));
  memset(&info, 0, sizeof(info));
  memset(table, 0, sizeof(table));
  memset(check_flag, 0, sizeof(check_flag));

  my_sit = EAST;
  turn = EAST;
  card_point = 0;
  info.dealer = EAST;
  info.wind = EAST; /* 東風圈（1-indexed，對應 mjdef.h EAST=1） */

  snprintf((char*)my_name, sizeof(my_name), "Sensei_Tester");
  snprintf(player[EAST].name, sizeof(player[EAST].name), "Sensei_Tester");
  player[EAST].money = DEFAULT_MONEY;
  player[EAST].sit = EAST;
  player[EAST].in_table = 1;
  table[EAST] = EAST; /* 標記東家座位啟用 */
}

/* 顯示可用指令說明 */
void print_help(void) {
  printf("%sAvailable Commands:%s\n", CLR_HEADER, CLR_RESET);
  printf(
      "  %shand <c1> <c2>...%s : Set your hand: 1-9 (Wan), 11-19 (Suo), 21-29 "
      "(Tong), 31-34 (Winds), 41-43 (Dragons). Max 16.\n",
      CLR_INFO, CLR_RESET);
  printf("  %sname <new_name>%s   : Set player name.\n", CLR_INFO, CLR_RESET);
  printf("  %sflag <type> <0|1>%s  : Set flags (eat, pong, kang, win).\n",
         CLR_INFO, CLR_RESET);
  printf(
      "  %srun [phase card from]%s: Run AI decision. Args optional if JSON "
      "loaded.\n",
      CLR_INFO, CLR_RESET);
  printf(
      "  %s{...}%s               : Paste 'kifu dump' (nested) or legacy flat "
      "JSON state.\n",
      CLR_INFO, CLR_RESET);
  printf("  %sstatus%s            : Show current mock state and config.\n",
         CLR_INFO, CLR_RESET);
  printf("  %ssession%s           : Reset/Create AI session.\n", CLR_INFO,
         CLR_RESET);
  printf("  %sdebug <0|1>%s       : Toggle AI verbose debugging.\n", CLR_INFO,
         CLR_RESET);
  printf("  %sclear%s             : Reset mock state.\n", CLR_INFO, CLR_RESET);
  printf("  %shelp%s              : Show this message.\n", CLR_INFO, CLR_RESET);
  printf("  %sexit%s              : Quit.\n", CLR_INFO, CLR_RESET);
  printf("\n%sConfiguration Notes:%s\n", CLR_WARN, CLR_RESET);
  printf("  - %sAI_ENDPOINT%s: Set URL (default: http://localhost:8000).\n",
         CLR_INFO, CLR_RESET);
  printf("  - %sAI_TOKEN%s   : Set Bearer token for auth.\n", CLR_INFO,
         CLR_RESET);
  printf(
      "  - Sensei uses the same logic as the main game to assign endpoints.\n");
  printf(
      "  - If endpoint ends in ':query', Reasoning Engine mode is enabled.\n");
}

/* 顯示目前模擬狀態與 AI 設定 */
void print_status(void) {
  printf("%s--- Current Mock State ---%s\n", CLR_HEADER, CLR_RESET);
  printf("%sEndpoint:%s %s\n", CLR_INFO, CLR_RESET, ai_get_endpoint());
  printf("%sSeat:%s %d  %sDealer:%s %d  %sWind:%s %d  %sTurn:%s %d  "
         "%sRemain:%s %d\n",
         CLR_INFO, CLR_RESET, my_sit, CLR_INFO, CLR_RESET, info.dealer,
         CLR_INFO, CLR_RESET, info.wind, CLR_INFO, CLR_RESET, turn, CLR_INFO,
         CLR_RESET, 144 - card_point);

  if (is_valid_seat(my_sit)) {
    printf("%sHand (%d cards):%s ", CLR_INFO, pool[my_sit].num, CLR_RESET);
    for (int i = 0; i < pool[my_sit].num; i++) {
      printf("%d ", (int)(unsigned char)pool[my_sit].card[i]);
    }
    printf("\n");

    if (pool[my_sit].out_card_index > 0) {
      printf("%sMelds (%d):%s ", CLR_INFO, pool[my_sit].out_card_index,
             CLR_RESET);
      for (int i = 0; i < pool[my_sit].out_card_index; i++) {
        printf("[type=%d card=%d] ", (int)pool[my_sit].out_card[i][0],
               (int)(unsigned char)pool[my_sit].out_card[i][1]);
      }
      printf("\n");
    }

    int flower_count = 0;
    for (int i = 0; i < 8; i++) {
      if (pool[my_sit].flower[i]) flower_count++;
    }
    if (flower_count > 0) {
      printf("%sFlowers (%d):%s ", CLR_INFO, flower_count, CLR_RESET);
      for (int i = 0; i < 8; i++) {
        if (pool[my_sit].flower[i]) printf("%d ", i);
      }
      printf("\n");
    }

#ifdef POOL_MAX_DISCARDS
    if (pool[my_sit].discard_count > 0) {
      printf("%sMy Discards (%d):%s ", CLR_INFO, pool[my_sit].discard_count,
             CLR_RESET);
      for (int i = 0; i < pool[my_sit].discard_count; i++) {
        printf("%d ", (int)(unsigned char)pool[my_sit].discards[i]);
      }
      printf("\n");
    }
#endif

    printf("%sFlags:%s Eat:%d Pong:%d Kang:%d Win:%d\n", CLR_INFO, CLR_RESET,
           check_flag[my_sit][1], check_flag[my_sit][2], check_flag[my_sit][3],
           check_flag[my_sit][4]);
  }

  if (ai_is_enabled()) {
    const char* sid = ai_get_session_id();
    printf("%sAI Session:%s ACTIVE (ID: %s)\n", CLR_SUCCESS, CLR_RESET,
           sid[0] ? sid : "none");
  } else {
    printf("%sAI Session:%s INACTIVE (run 'session' to start)\n", CLR_WARN,
           CLR_RESET);
  }

  if (last_card != -1) {
    printf("%sLast Context:%s phase=%s card=%d from=%d\n", CLR_INFO, CLR_RESET,
           last_phase, last_card, last_from);
  }
  printf("---------------------------\n");
}

/* 切換 AI 除錯模式 */
void handle_debug(char* line) {
  int val = 0;
  if (sscanf(line, "debug %d", &val) == 1) {
    if (val) {
      setenv("AI_DEBUG", "1", 1);
      printf("%sAI Debugging ENABLED.%s\n", CLR_SUCCESS, CLR_RESET);
    } else {
      setenv("AI_DEBUG", "0", 1);
      printf("%sAI Debugging DISABLED.%s\n", CLR_WARN, CLR_RESET);
    }
    ai_init(); /* 重新讀取環境變數 */
  } else {
    printf("%sUsage: debug <0|1>%s\n", CLR_WARN, CLR_RESET);
  }
}

/* 格式化列印 JSON 字串 */
void print_json(const char* label, const char* json_str) {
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

/* 執行 AI 決策請求並顯示結果 */
void handle_run(char* line) {
  char phase_str[16] = "";
  int card = -1;
  int from_seat = 0;
  int n = sscanf(line, "run %15s %d %d", phase_str, &card, &from_seat);

  if (n < 2) {
    /* 若未指定參數則沿用上次載入之 JSON 上下文 */
    if (last_card != -1 && last_phase[0] != '\0') {
      snprintf(phase_str, sizeof(phase_str), "%s", last_phase);
      card = last_card;
      from_seat = last_from;
      printf("%sUsing last context: %s %d %d%s\n", CLR_INFO, phase_str, card,
             from_seat, CLR_RESET);
    } else {
      printf("%sUsage: run <discard|claim> <card> [from]%s\n", CLR_WARN,
             CLR_RESET);
      return;
    }
  }

  ai_phase_t phase;
  if (strcmp(phase_str, "discard") == 0) {
    phase = AI_PHASE_DISCARD;
  } else if (strcmp(phase_str, "claim") == 0) {
    phase = AI_PHASE_CLAIM;
  } else {
    printf("%sInvalid phase '%s'. Use 'discard' or 'claim'.%s\n", CLR_ERROR,
           phase_str, CLR_RESET);
    return;
  }

  if (!ai_is_enabled()) {
    printf("%sAI is not enabled. Run 'session' first.%s\n", CLR_WARN,
           CLR_RESET);
    return;
  }

  /* 顯示序列化後的請求內容 */
  char* state = ai_serialize_state(phase, card, from_seat);
  print_json("Request Payload", state);
  free(state);

  printf("%sWaiting for AI...%s\n", CLR_INFO, CLR_RESET);
  ai_decision_t d = ai_get_decision(phase, card, from_seat);

  static const char* actions[] = {"NONE", "DISCARD", "EAT", "PONG",
                                  "KANG", "WIN",     "PASS"};
  const int action_count = (int)(sizeof(actions) / sizeof(actions[0]));
  const int action_idx = (int)d.action;
  const char* action_name =
      (action_idx >= 0 && action_idx < action_count) ? actions[action_idx]
                                                     : "UNKNOWN";
  printf("\n%s>>> AI DECISION: %s (card %d)%s\n", CLR_SUCCESS, action_name,
         d.card, CLR_RESET);
  if (d.action == AI_ACTION_EAT) {
    printf("%s>>> Meld cards: %d, %d%s\n", CLR_SUCCESS, d.meld_cards[0],
           d.meld_cards[1], CLR_RESET);
  }
}

/* 解析 players 陣列中的單一玩家節點（符合 ai_serialize_state() 巢狀格式） */
static void parse_player_entry(const cJSON* p_obj) {
  cJSON* seat_item = cJSON_GetObjectItem(p_obj, "seat");
  if (!cJSON_IsNumber(seat_item) || !is_valid_seat(seat_item->valueint)) {
    return;
  }

  int seat = seat_item->valueint;
  table[seat] = seat;
  player[seat].sit = seat;
  player[seat].in_table = 1;

  cJSON* is_me = cJSON_GetObjectItem(p_obj, "is_me");
  if (cJSON_IsTrue(is_me)) {
    my_sit = seat;
    copy_str(player[seat].name, sizeof(player[seat].name),
             (const char*)my_name);
  } else if (player[seat].name[0] == '\0') {
    snprintf(player[seat].name, sizeof(player[seat].name), "Seat_%d", seat);
  }

  cJSON* score = cJSON_GetObjectItem(p_obj, "score");
  if (cJSON_IsNumber(score)) {
    player[seat].money = (long)score->valuedouble;
  }

  /* 手牌（自家提供完整 hand 陣列；他家僅提供 hand_count） */
  cJSON* hand = cJSON_GetObjectItem(p_obj, "hand");
  cJSON* hand_count = cJSON_GetObjectItem(p_obj, "hand_count");
  if (cJSON_IsArray(hand)) {
    pool[seat].num = 0;
    int sz = cJSON_GetArraySize(hand);
    int max_cards = (int)(sizeof(pool[seat].card) / sizeof(pool[seat].card[0]));
    if (max_cards > 17) {
      max_cards = 17;
    }
    for (int i = 0; i < sz && pool[seat].num < max_cards; i++) {
      cJSON* c = cJSON_GetArrayItem(hand, i);
      if (cJSON_IsNumber(c)) {
        pool[seat].card[pool[seat].num++] = (char)c->valueint;
      }
    }
  } else if (cJSON_IsNumber(hand_count)) {
    int hc = hand_count->valueint;
    if (hc < 0) hc = 0;
    if (hc > 17) hc = 17;
    pool[seat].num = hc;
  }

  /* 明牌副露（吃/碰/槓） */
  cJSON* melds = cJSON_GetObjectItem(p_obj, "melds");
  if (cJSON_IsArray(melds)) {
    pool[seat].out_card_index = 0;
    int max_melds =
        (int)(sizeof(pool[seat].out_card) / sizeof(pool[seat].out_card[0]));
    int m_sz = cJSON_GetArraySize(melds);
    for (int i = 0; i < m_sz && pool[seat].out_card_index < max_melds; i++) {
      cJSON* meld = cJSON_GetArrayItem(melds, i);
      if (!cJSON_IsObject(meld)) {
        continue;
      }
      cJSON* m_type = cJSON_GetObjectItem(meld, "type");
      cJSON* m_card = cJSON_GetObjectItem(meld, "card");
      if (cJSON_IsNumber(m_type) && cJSON_IsNumber(m_card)) {
        int idx = pool[seat].out_card_index;
        memset(pool[seat].out_card[idx], 0, sizeof(pool[seat].out_card[idx]));
        pool[seat].out_card[idx][0] = (char)m_type->valueint;
        pool[seat].out_card[idx][1] = (char)m_card->valueint;
        pool[seat].out_card_index++;
      }
    }
  }

  /* 花牌（支援 0..7 索引或 51..58 牌號） */
  cJSON* flowers = cJSON_GetObjectItem(p_obj, "flowers");
  if (cJSON_IsArray(flowers)) {
    memset(pool[seat].flower, 0, sizeof(pool[seat].flower));
    int f_sz = cJSON_GetArraySize(flowers);
    for (int i = 0; i < f_sz; i++) {
      cJSON* f_item = cJSON_GetArrayItem(flowers, i);
      if (!cJSON_IsNumber(f_item)) {
        continue;
      }
      int f = f_item->valueint;
      if (f >= 0 && f < 8) {
        pool[seat].flower[f] = 1;
      } else if (f >= 51 && f <= 58) {
        pool[seat].flower[f - 51] = 1;
      }
    }
  }

#ifdef POOL_MAX_DISCARDS
  /* 棄牌歷程（待 Phase 2 qkmj.h 定義 POOL_MAX_DISCARDS 後自動啟用） */
  cJSON* discards = cJSON_GetObjectItem(p_obj, "discards");
  if (cJSON_IsArray(discards)) {
    pool[seat].discard_count = 0;
    int d_sz = cJSON_GetArraySize(discards);
    for (int i = 0; i < d_sz && pool[seat].discard_count < POOL_MAX_DISCARDS;
         i++) {
      cJSON* d_item = cJSON_GetArrayItem(discards, i);
      if (cJSON_IsNumber(d_item)) {
        pool[seat].discards[pool[seat].discard_count++] =
            (char)d_item->valueint;
      }
    }
  }
#endif
}

/* 更新 legal_actions 至自家 check_flag */
static void apply_legal_actions(const cJSON* actions) {
  static const char* kFlagKeys[4] = {"can_eat", "can_pong", "can_kang",
                                     "can_win"};
  if (!cJSON_IsObject(actions) || !is_valid_seat(my_sit)) {
    return;
  }

  /* 先清空舊旗標，避免不同階段殘留前一次狀態 */
  for (int i = 1; i <= 4; i++) {
    check_flag[my_sit][i] = 0;
  }
  for (int i = 0; i < 4; i++) {
    cJSON* flag_item = cJSON_GetObjectItem(actions, kFlagKeys[i]);
    if (cJSON_IsBool(flag_item)) {
      check_flag[my_sit][i + 1] = cJSON_IsTrue(flag_item) ? 1 : 0;
    }
  }
  printf("%sMock Flags -> Updated%s\n", CLR_INFO, CLR_RESET);
}

/* 載入 JSON 牌局狀態：同時支援 kifu dump 巢狀格式與舊版扁平格式 */
void handle_json(const char* json_str) {
  cJSON* root = cJSON_Parse(json_str);
  if (!root || !cJSON_IsObject(root)) {
    printf("%sFailed to parse JSON state.%s\n", CLR_ERROR, CLR_RESET);
    if (root) cJSON_Delete(root);
    return;
  }

  /* 選擇性更新玩家名稱 */
  cJSON* user_id = cJSON_GetObjectItem(root, "user_id");
  if (cJSON_IsString(user_id) && user_id->valuestring != NULL &&
      user_id->valuestring[0] != '\0') {
    snprintf((char*)my_name, sizeof(my_name), "%s", user_id->valuestring);
  }

  /* 解析巢狀 context 物件（若無則向下相容讀取頂層扁平欄位） */
  cJSON* context = cJSON_GetObjectItem(root, "context");
  if (!cJSON_IsObject(context)) {
    context = NULL;
  }

  if (context) {
    cJSON* round_wind = cJSON_GetObjectItem(context, "round_wind");
    if (cJSON_IsNumber(round_wind) && is_valid_seat(round_wind->valueint)) {
      info.wind = round_wind->valueint;
    }

    cJSON* dealer = cJSON_GetObjectItem(context, "dealer");
    if (cJSON_IsNumber(dealer) && is_valid_seat(dealer->valueint)) {
      info.dealer = dealer->valueint;
    }

    cJSON* turn_seat = cJSON_GetObjectItem(context, "turn_seat");
    if (cJSON_IsNumber(turn_seat) && is_valid_seat(turn_seat->valueint)) {
      turn = turn_seat->valueint;
    }

    cJSON* remain_cards = cJSON_GetObjectItem(context, "remain_cards");
    if (cJSON_IsNumber(remain_cards)) {
      int cp = 144 - remain_cards->valueint;
      if (cp < 0) cp = 0;
      if (cp > 144) cp = 144;
      card_point = cp;
    }
  }

  /* 更新自家座位（優先 context.my_seat，相容頂層 my_seat） */
  cJSON* my_seat = context ? cJSON_GetObjectItem(context, "my_seat") : NULL;
  if (!cJSON_IsNumber(my_seat)) {
    my_seat = cJSON_GetObjectItem(root, "my_seat");
  }
  if (cJSON_IsNumber(my_seat) && is_valid_seat(my_seat->valueint)) {
    my_sit = my_seat->valueint;
    if (table[my_sit] == 0) {
      table[my_sit] = my_sit;
    }
    printf("%sMock Seat -> %d%s\n", CLR_INFO, my_sit, CLR_RESET);
  }

  /* 解析玩家陣列（kifu dump 格式）或舊版頂層 hand 陣列 */
  cJSON* players = cJSON_GetObjectItem(root, "players");
  if (cJSON_IsArray(players)) {
    memset(table, 0, sizeof(table));
    memset(pool, 0, sizeof(pool));
    int p_sz = cJSON_GetArraySize(players);
    int loaded_players = 0;
    for (int i = 0; i < p_sz; i++) {
      cJSON* p_obj = cJSON_GetArrayItem(players, i);
      if (cJSON_IsObject(p_obj)) {
        parse_player_entry(p_obj);
        loaded_players++;
      }
    }
    if (is_valid_seat(my_sit)) {
      if (table[my_sit] == 0) {
        table[my_sit] = my_sit;
      }
      copy_str(player[table[my_sit]].name, sizeof(player[table[my_sit]].name),
               (const char*)my_name);
    }
    printf("%sMock Table -> Loaded %d player(s), Wind=%d, Dealer=%d, "
           "MySeat=%d (%d cards)%s\n",
           CLR_INFO, loaded_players, info.wind, info.dealer, my_sit,
           is_valid_seat(my_sit) ? pool[my_sit].num : 0, CLR_RESET);
  } else {
    /* 舊版扁平格式：直接讀取頂層 hand 陣列 */
    cJSON* hand = cJSON_GetObjectItem(root, "hand");
    if (cJSON_IsArray(hand) && is_valid_seat(my_sit)) {
      table[my_sit] = my_sit;
      pool[my_sit].num = 0;
      int sz = cJSON_GetArraySize(hand);
      int max_cards =
          (int)(sizeof(pool[my_sit].card) / sizeof(pool[my_sit].card[0]));
      if (max_cards > 17) {
        max_cards = 17;
      }
      for (int i = 0; i < sz && pool[my_sit].num < max_cards; i++) {
        cJSON* c = cJSON_GetArrayItem(hand, i);
        if (cJSON_IsNumber(c)) {
          pool[my_sit].card[pool[my_sit].num++] = (char)c->valueint;
        }
      }
      printf("%sMock Hand -> Updated (%d cards)%s\n", CLR_INFO,
             pool[my_sit].num, CLR_RESET);
    }
  }

  /* 更新合法動作旗標 */
  cJSON* actions = cJSON_GetObjectItem(root, "legal_actions");
  apply_legal_actions(actions);

  /* 解析 event / phase 上下文供 'run' 指令快速執行 */
  cJSON* event = cJSON_GetObjectItem(root, "event");
  if (!cJSON_IsObject(event)) {
    event = NULL;
  }

  cJSON* phase = context ? cJSON_GetObjectItem(context, "phase") : NULL;
  if (!cJSON_IsString(phase)) {
    phase = cJSON_GetObjectItem(root, "phase");
  }

  cJSON* new_card = event ? cJSON_GetObjectItem(event, "new_card") : NULL;
  if (!cJSON_IsNumber(new_card)) {
    new_card = cJSON_GetObjectItem(root, "new_card");
  }

  cJSON* from_seat = event ? cJSON_GetObjectItem(event, "from_seat") : NULL;
  if (!cJSON_IsNumber(from_seat)) {
    from_seat = cJSON_GetObjectItem(root, "from_seat");
  }

  const char* phase_str = NULL;
  if (cJSON_IsString(phase) && phase->valuestring != NULL) {
    phase_str = phase->valuestring;
  } else if (cJSON_IsObject(actions) &&
             cJSON_IsTrue(cJSON_GetObjectItem(actions, "can_discard"))) {
    phase_str = "discard";
  } else if (cJSON_IsNumber(from_seat)) {
    phase_str = "claim";
  }

  if (phase_str && cJSON_IsNumber(new_card)) {
    snprintf(last_phase, sizeof(last_phase), "%s", phase_str);
    last_card = new_card->valueint;
    last_from = cJSON_IsNumber(from_seat) ? from_seat->valueint : 0;

    printf("%sContext Captured: %s card %d (from %d). Type 'run' to test this "
           "state.%s\n",
           CLR_WARN, last_phase, last_card, last_from, CLR_RESET);
  }

  cJSON_Delete(root);
}

/* 手動設定自家手牌 */
void handle_hand(char* line) {
  if (!is_valid_seat(my_sit)) {
    printf("%sInvalid seat: %d%s\n", CLR_ERROR, my_sit, CLR_RESET);
    return;
  }
  char* p = line + 4; /* 跳過 "hand" */
  pool[my_sit].num = 0;
  while (*p) {
    while (*p && !isdigit((unsigned char)*p)) {
      p++;
    }
    if (!*p) {
      break;
    }
    if (pool[my_sit].num >= 16) {
      break;
    }
    pool[my_sit].card[pool[my_sit].num++] = (char)atoi(p);
    while (*p && isdigit((unsigned char)*p)) {
      p++;
    }
  }
  printf("%sHand updated (%d cards).%s\n", CLR_SUCCESS, pool[my_sit].num,
         CLR_RESET);
}

/* 設定自家吃/碰/槓/胡旗標 */
void handle_flag(char* line) {
  char type[16];
  int val = 0;
  if (!is_valid_seat(my_sit)) {
    printf("%sInvalid seat: %d%s\n", CLR_ERROR, my_sit, CLR_RESET);
    return;
  }
  if (sscanf(line, "flag %15s %d", type, &val) < 2) {
    printf("%sUsage: flag <eat|pong|kang|win> <0|1>%s\n", CLR_WARN, CLR_RESET);
    return;
  }

  if (strcmp(type, "eat") == 0) {
    check_flag[my_sit][1] = val;
  } else if (strcmp(type, "pong") == 0) {
    check_flag[my_sit][2] = val;
  } else if (strcmp(type, "kang") == 0) {
    check_flag[my_sit][3] = val;
  } else if (strcmp(type, "win") == 0) {
    check_flag[my_sit][4] = val;
  } else {
    printf("%sUnknown flag type.%s\n", CLR_ERROR, CLR_RESET);
  }
}

/* 設定模擬玩家名稱 */
void handle_name(char* line) {
  char new_name[50];
  if (sscanf(line, "name %49s", new_name) == 1) {
    copy_str((char*)my_name, sizeof(my_name), new_name);
    if (is_valid_seat(my_sit)) {
      int p_idx =
          (table[my_sit] > 0 && table[my_sit] < MAX_PLAYER) ? table[my_sit]
                                                            : my_sit;
      copy_str(player[p_idx].name, sizeof(player[p_idx].name), new_name);
    }
    printf("%sPlayer name updated to: %s%s\n", CLR_SUCCESS, new_name,
           CLR_RESET);
  } else {
    printf("%sUsage: name <new_name>%s\n", CLR_WARN, CLR_RESET);
  }
}

int main(void) {
  char line[8192]; /* 加大緩衝區以容納完整的 kifu dump JSON 貼上 */

  printf("%s==========================================%s\n", CLR_HEADER,
         CLR_RESET);
  printf("%s           QKMJ AI SENSEI (Shell)         %s\n", CLR_HEADER,
         CLR_RESET);
  printf("%s==========================================%s\n", CLR_HEADER,
         CLR_RESET);
  printf("Type 'help' for commands.\n\n");

  init_mock_state();
  ai_init();

  while (1) {
    printf("%ssensei> %s", CLR_PROMPT, CLR_RESET);
    if (!fgets(line, sizeof(line), stdin)) {
      break;
    }

    /* 移除行尾換行字元 */
    line[strcspn(line, "\r\n")] = '\0';

    /* 略過前導空白，容許帶空白的 JSON 貼上 */
    char* trimmed = line;
    while (*trimmed && isspace((unsigned char)*trimmed)) {
      trimmed++;
    }
    if (*trimmed == '\0') {
      continue;
    }

    if (trimmed[0] == '{') {
      handle_json(trimmed);
    } else if (strncmp(trimmed, "help", 4) == 0) {
      print_help();
    } else if (strncmp(trimmed, "status", 6) == 0) {
      print_status();
    } else if (strncmp(trimmed, "exit", 4) == 0 ||
               strncmp(trimmed, "quit", 4) == 0) {
      break;
    } else if (strncmp(trimmed, "hand", 4) == 0) {
      handle_hand(trimmed);
    } else if (strncmp(trimmed, "name", 4) == 0) {
      handle_name(trimmed);
    } else if (strncmp(trimmed, "flag", 4) == 0) {
      handle_flag(trimmed);
    } else if (strncmp(trimmed, "run", 3) == 0) {
      handle_run(trimmed);
    } else if (strncmp(trimmed, "debug", 5) == 0) {
      handle_debug(trimmed);
    } else if (strncmp(trimmed, "session", 7) == 0) {
      ai_set_enabled(1);
      if (ai_is_enabled()) {
        printf("%sAI session initialized successfully.%s\n", CLR_SUCCESS,
               CLR_RESET);
      } else {
        printf("%sAI session initialization FAILED.%s\n", CLR_ERROR, CLR_RESET);
      }
    } else if (strncmp(trimmed, "clear", 5) == 0) {
      init_mock_state();
      last_phase[0] = '\0';
      last_card = -1;
      last_from = 0;
      printf("%sState reset.%s\n", CLR_SUCCESS, CLR_RESET);
    } else {
      printf("%sUnknown command: %s. Type 'help' for list.%s\n", CLR_WARN,
             trimmed, CLR_RESET);
    }
  }

  ai_cleanup();
  printf("Goodbye!\n");
  return 0;
}
