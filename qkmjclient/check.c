#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mjdef.h"
#include "protocol.h"
#include "protocol_def.h"
#include "qkmj.h"

/* 將 JSON 封包廣播給牌桌上除 exclude_player_id 以外的所有遠端玩家（並釋放 payload） */
static void broadcast_to_table(int exclude_player_id, int msg_id,
                               cJSON* payload) {
  if (payload == NULL) {
    return;
  }
  for (int k = 2; k < MAX_PLAYER; k++) {
    if (player[k].in_table && k != exclude_player_id) {
      cJSON* dup = cJSON_Duplicate(payload, 1);
      if (dup != NULL) {
        send_json(player[k].sockfd, msg_id, dup);
      }
    }
  }
  cJSON_Delete(payload);
}

/* 廣播指定座位之摸牌／副露新牌提示給牌桌上其他遠端玩家 */
static void broadcast_show_new_card(int sit, int mode) {
  cJSON* payload = cJSON_CreateObject();
  if (payload == NULL) {
    return;
  }
  cJSON_AddNumberToObject(payload, "sit", sit);
  cJSON_AddNumberToObject(payload, "mode", mode);
  broadcast_to_table(table[sit], MSG_SHOW_NEW_CARD, payload);
}

/* 通知遠端玩家執行吃／碰／槓動作 */
static void send_remote_epk(int sit, int epk_type) {
  cJSON* payload = cJSON_CreateObject();
  if (payload == NULL) {
    return;
  }
  cJSON_AddNumberToObject(payload, "card", epk_type);
  send_json(player[table[sit]].sockfd, MSG_EPK, payload);
}

/* 清除指定座位的吃／碰／槓／胡／聽判定旗標 */
void clear_check_flag(int sit) {
  for (int j = 1; j < 6; j++) {
    check_flag[sit][j] = 0;
  }
}

/* 搜尋手牌中指定牌面的索引；card == 0 回傳 0，找不到回傳 -1 */
int search_card(int sit, int card) {
  if (card == 0) {
    return 0;
  }
  for (int i = 0; i < pool[sit].num; i++) {
    if (pool[sit].card[i] == card) {
      return i;
    }
  }
  return -1;
}

/* 檢查是否可槓牌：手中三張暗刻加第四張回傳 1，自摸碰牌加槓回傳 2，否則 0 */
int check_kang(int sit, int card) {
  if (card == 0) {
    return 0;
  }

  /* 檢查手牌（已排序）中是否有三張相同牌 */
  for (int i = 0; i < pool[sit].num - 2; i++) {
    if (pool[sit].card[i] == card && pool[sit].card[i + 1] == card &&
        pool[sit].card[i + 2] == card) {
      return 1;
    }
  }

  /* 檢查既有碰牌副露是否可於自己摸牌時加槓 */
  for (int i = 0; i < pool[sit].out_card_index; i++) {
    if (pool[sit].out_card[i][0] == PONG && pool[sit].out_card[i][1] == card &&
        sit == card_owner) {
      return 2;
    }
  }
  return 0;
}

/* 檢查是否可碰牌（手牌中已有兩張相同牌） */
int check_pong(int sit, int card) {
  if (card == 0) {
    return 0;
  }
  for (int i = 0; i < pool[sit].num - 1; i++) {
    if (pool[sit].card[i] == card && pool[sit].card[i + 1] == card) {
      return 1;
    }
  }
  return 0;
}

/* 檢查是否可吃牌（僅上家打出之數牌 1~29 可由下家吃進組成順子） */
bool check_eat(int sit, int card) {
  if (next_turn(turn) != sit) {
    return false;
  }
  if (card < 1 || card > 29) {
    return false;
  }

  bool can_eat = false;
  int rank = card % 10;
  switch (rank) {
    case 1:
      if (search_card(sit, card + 1) >= 0 && search_card(sit, card + 2) >= 0) {
        can_eat = true;
      }
      break;
    case 2:
      if (search_card(sit, card - 1) >= 0 && search_card(sit, card + 1) >= 0) {
        can_eat = true;
      }
      if (search_card(sit, card + 1) >= 0 && search_card(sit, card + 2) >= 0) {
        can_eat = true;
      }
      break;
    case 3:
    case 4:
    case 5:
    case 6:
    case 7:
      if (search_card(sit, card - 2) >= 0 && search_card(sit, card - 1) >= 0) {
        can_eat = true;
      }
      if (search_card(sit, card - 1) >= 0 && search_card(sit, card + 1) >= 0) {
        can_eat = true;
      }
      if (search_card(sit, card + 1) >= 0 && search_card(sit, card + 2) >= 0) {
        can_eat = true;
      }
      break;
    case 8:
      if (search_card(sit, card - 2) >= 0 && search_card(sit, card - 1) >= 0) {
        can_eat = true;
      }
      if (search_card(sit, card - 1) >= 0 && search_card(sit, card + 1) >= 0) {
        can_eat = true;
      }
      break;
    case 9:
      if (search_card(sit, card - 2) >= 0 && search_card(sit, card - 1) >= 0) {
        can_eat = true;
      }
      break;
    default:
      break;
  }
  return can_eat;
}

/* 更新指定座位對指定牌面的吃／碰／槓／胡判定旗標 */
void check_card(int sit, int card) {
  clear_check_flag(sit);
  check_flag[sit][1] = check_eat(sit, card);
  check_flag[sit][2] = check_pong(sit, card);
  check_flag[sit][3] = check_kang(sit, card);
  check_flag[sit][4] = check_make(sit, card, 0);
}

/* 開局配牌階段之補花處理 */
int check_begin_flower(int sit, int card, int position) {
  if (card < 51 || card > 58) {
    return 0;
  }

  cJSON* payload = cJSON_CreateObject();
  if (payload != NULL) {
    cJSON_AddNumberToObject(payload, "card", card);
    cJSON_AddNumberToObject(payload, "pos", position);
    cJSON_AddNumberToObject(payload, "sit", sit);
    broadcast_to_table(1, MSG_FLOWER, payload);
  }

  draw_flower(sit, card);
  card = mj[card_point++];
  if (sit == my_sit) {
    change_card(position, card);
  } else {
    pool[sit].card[position] = (char)card;
    cJSON* change_payload = cJSON_CreateObject();
    if (change_payload != NULL) {
      cJSON_AddNumberToObject(change_payload, "pos", position);
      cJSON_AddNumberToObject(change_payload, "card", card);
      send_json(player[table[sit]].sockfd, MSG_CHANGE_CARD, change_payload);
    }
  }
  return 1;
}

/* 行牌階段摸到花牌之補花處理 */
int check_flower(int sit, int card) {
  if (card < 51 || card > 58) {
    return 0;
  }

  cJSON* payload = cJSON_CreateObject();
  if (payload != NULL) {
    cJSON_AddNumberToObject(payload, "sit", sit);
    cJSON_AddNumberToObject(payload, "card", card);
  }

  draw_flower(sit, card);
  if (in_join) {
    if (payload != NULL) {
      send_json(table_sockfd, MSG_FLOWER, payload);
    }
  } else {
    broadcast_to_table(1, MSG_FLOWER, payload);

    /* 桌長補花由下一輪 action_draw_card() 摸取一張補牌，不額外消耗牌山 */
    card_owner = my_sit;
    play_mode = GET_CARD;
    attron(A_REVERSE);
    show_card(10, INDEX_X + 16 * 2 + 1, INDEX_Y + 1, 1);
    attroff(A_REVERSE);
    wrefresh(stdscr);
    return_cursor();
  }
  return 1;
}

/* 廣播四家完整手牌資料（用於胡牌亮牌階段） */
void send_pool_card(void) {
  cJSON* payload = cJSON_CreateObject();
  if (payload == NULL) {
    return;
  }
  cJSON* p_array = cJSON_CreateArray();
  if (p_array == NULL) {
    cJSON_Delete(payload);
    return;
  }
  cJSON_AddItemToObject(payload, "pool", p_array);

  for (int i = 1; i <= 4; i++) {
    cJSON* hand = cJSON_CreateArray();
    if (hand == NULL) {
      cJSON_Delete(payload);
      return;
    }
    for (int j = 0; j < 16; j++) {
      cJSON_AddItemToArray(hand, cJSON_CreateNumber(pool[i].card[j]));
    }
    cJSON_AddItemToArray(p_array, hand);
  }

  broadcast_to_table(1, MSG_POOL_INFO, payload);
}

/* 依放槍者下家順序檢查胡牌宣告（支援截胡優先權） */
static bool try_handle_make(void) {
  int sit = card_owner;
  for (int step = 1; step <= 4; step++) {
    sit = next_turn(sit);
    if (check_for[sit] != MAKE) {
      continue;
    }
    send_pool_card();
    cJSON* payload = cJSON_CreateObject();
    if (payload != NULL) {
      cJSON_AddNumberToObject(payload, "user_id", sit);
      cJSON_AddNumberToObject(payload, "type", current_card);
      broadcast_to_table(1, MSG_MAKE, payload);
    }
    process_make(sit, current_card);
    return true;
  }
  return false;
}

/* 檢查並處理槓牌宣告（暗槓 11／明槓 3／加槓 12） */
static bool try_handle_kang(void) {
  for (int sit = 1; sit <= 4; sit++) {
    if (check_for[sit] != KANG) {
      continue;
    }
    card_owner = sit;
    int epk_type = 12; /* 手牌無對應牌時為碰牌加槓 */
    if (search_card(sit, current_card) >= 0) {
      epk_type = (turn == sit) ? 11 : KANG; /* 自摸為暗槓，他家打出為明槓 */
    }

    if (table[sit] == 1) {
      process_epk(epk_type);
    } else {
      send_remote_epk(sit, epk_type);
      show_newcard(turn, 1);
      return_cursor();
    }
    turn = sit;
    broadcast_show_new_card(sit, 1);
    return true;
  }
  return false;
}

/* 檢查並處理碰牌宣告 */
static bool try_handle_pong(void) {
  for (int sit = 1; sit <= 4; sit++) {
    if (check_for[sit] != PONG) {
      continue;
    }
    card_owner = sit;
    if (table[sit] == 1) {
      process_epk(PONG);
    } else {
      send_remote_epk(sit, PONG);
      show_newcard(sit, 2);
      return_cursor();
    }
    turn = sit;
    broadcast_show_new_card(sit, 2);
    return true;
  }
  return false;
}

/* 檢查並處理吃牌宣告（型態 7=低吃、8=中吃、9=高吃） */
static bool try_handle_eat(void) {
  for (int sit = 1; sit <= 4; sit++) {
    if (check_for[sit] < 7 || check_for[sit] > 9) {
      continue;
    }
    card_owner = sit;
    if (table[sit] == 1) {
      process_epk(check_for[sit]);
    } else {
      send_remote_epk(sit, check_for[sit]);
      show_newcard(sit, 2);
      return_cursor();
    }
    turn = sit;
    broadcast_show_new_card(sit, 2);
    return true;
  }
  return false;
}

/* 依優先權（胡 > 槓 > 碰 > 吃）裁決各家宣告並更新回合狀態 */
void compare_check(void) {
  next_player_request = 0;

  bool handled = try_handle_make() || try_handle_kang() || try_handle_pong() ||
                 try_handle_eat();
  if (!handled && !getting_card) {
    next_player_request = 1;
  }

  for (int i = 1; i <= 4; i++) {
    check_for[i] = 0;
  }
  getting_card = 0;
}
