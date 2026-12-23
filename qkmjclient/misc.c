#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <wchar.h>

#include "ai_client.h"
#include "mjdef.h"
#include "qkmj.h"

#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif
#include "protocol.h"
#include "protocol_def.h"

/* 函式原型 */
int my_getch();

/* 依 UTF-8 前導位元組回傳預期位元組長度（無效前導位元組回傳 0） */
static int utf8_expected_len(unsigned char lead) {
  if ((lead & 0x80) == 0x00) return 1;
  if ((lead & 0xE0) == 0xC0) return 2;
  if ((lead & 0xF0) == 0xE0) return 3;
  if ((lead & 0xF8) == 0xF0) return 4;
  return 0;
}

/* 從指定位元組偏移往左移動一個完整 UTF-8 字元 */
static int utf8_prev_char_offset(const char* buf, int pos) {
  if (buf == NULL || pos <= 0) return 0;
  int idx = pos - 1;
  while (idx > 0 && (((unsigned char)buf[idx] & 0xC0) == 0x80)) {
    idx--;
  }
  return idx;
}

/* 從指定位元組偏移往右移動一個完整 UTF-8 字元 */
static int utf8_next_char_offset(const char* buf, int len, int pos) {
  if (buf == NULL || pos >= len) return len;
  int expected = utf8_expected_len((unsigned char)buf[pos]);
  if (expected <= 0) expected = 1;
  int limit = pos + expected;
  if (limit > len) limit = len;
  int idx = pos + 1;
  while (idx < limit && (((unsigned char)buf[idx] & 0xC0) == 0x80)) {
    idx++;
  }
  return idx;
}

/* 計算單一 UTF-8 字元在終端機上的顯示欄寬（1 或 2 欄；失敗時安全退回） */
static int utf8_char_display_width(const char* seq, int seq_len) {
  if (seq == NULL || seq_len <= 0) return 0;
  mbstate_t state;
  memset(&state, 0, sizeof(state));
  wchar_t wc = 0;
  size_t res = mbrtowc(&wc, seq, (size_t)seq_len, &state);
  if (res == (size_t)-1 || res == (size_t)-2) {
    return seq_len;
  }
  int w = wcwidth(wc);
  return (w >= 0) ? w : 1;
}

/* 計算 UTF-8 字串前 byte_len 位元組的總顯示欄寬 */
static int utf8_str_display_width(const char* buf, int byte_len) {
  int total_width = 0;
  int pos = 0;
  while (pos < byte_len) {
    int next_pos = utf8_next_char_offset(buf, byte_len, pos);
    total_width += utf8_char_display_width(buf + pos, next_pos - pos);
    pos = next_pos;
  }
  return total_width;
}

void send_game_log(const char* action, int card, cJSON* extra) {
  if (current_match_id[0] == '\0' || gps_sockfd <= 0) return;

  cJSON* log = cJSON_CreateObject();
  cJSON_AddStringToObject(log, "level", "game_trace");
  cJSON_AddStringToObject(log, "match_id", current_match_id);
  cJSON_AddNumberToObject(log, "move_serial", ++move_serial);
  cJSON_AddStringToObject(log, "user_id", (char*)my_name);
  cJSON_AddNumberToObject(log, "sit", my_sit);
  cJSON_AddBoolToObject(log, "is_ai", ai_is_enabled());
  if (ai_is_enabled()) {
    cJSON_AddStringToObject(log, "ai_session_id", ai_get_session_id());
  }
  cJSON_AddStringToObject(log, "action", action);
  cJSON_AddNumberToObject(log, "card", card);
  cJSON_AddNumberToObject(log, "timestamp", (double)time(NULL) * 1000.0);

  /* Serialize current state */
  char* state_json = ai_serialize_state(play_mode == THROW_CARD ? AI_PHASE_DISCARD : AI_PHASE_CLAIM, card, card_owner);
  if (state_json) {
    cJSON* state_obj = cJSON_Parse(state_json);
    if (state_obj) {
      cJSON_AddItemToObject(log, "state", state_obj);
    }
    free(state_json);
  }

  if (extra) {
    cJSON_AddItemToObject(log, "extra", cJSON_Duplicate(extra, 1));
  }

  send_json(gps_sockfd, MSG_LOG_TRACE, log);
}

void write_check(int check) {
  const char *action_str = "Pass";
  if (check == EAT || (check >= 7 && check <= 9)) action_str = "Eat";
  else if (check == PONG) action_str = "Pong";
  else if (check == KANG) action_str = "Kang";
  else if (check == MAKE) action_str = "Win";
  else if (check == TING) action_str = "Ting";
  
  if (check == 0) {
      cJSON *avail = cJSON_CreateObject();
      if (check_flag[my_sit][1]) cJSON_AddBoolToObject(avail, "can_eat", true);
      if (check_flag[my_sit][2]) cJSON_AddBoolToObject(avail, "can_pong", true);
      if (check_flag[my_sit][3]) cJSON_AddBoolToObject(avail, "can_kang", true);
      if (check_flag[my_sit][4]) cJSON_AddBoolToObject(avail, "can_win", true);
      send_game_log(action_str, current_card, avail);
      cJSON_Delete(avail);
  } else {
      send_game_log(action_str, current_card, NULL);
  }

  if (in_join) {
    cJSON* payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "action", check);
    send_json(table_sockfd, MSG_CHECK_RESULT, payload);
  } else {
    in_check[my_sit] = 0;
    check_for[my_sit] = check;
  }
}

float thinktime() {
  gettimeofday(&after, NULL);
  after.tv_sec -= before.tv_sec;
  after.tv_usec -= before.tv_usec;
  if (after.tv_usec < 0) {
    after.tv_sec--;
    after.tv_usec += 1000000;
  }
  float t = (float)after.tv_sec + (float)after.tv_usec / 1000000;
  return t;
}

void beep1() {
  if (set_beep) beep();
}

void wmvaddstr(WINDOW* win, int y, int x, char* str) {
  mvwaddstr(win, y, x, str);
}

/* 支援 UTF-8 多位元組輸入與退格的視窗字串讀取（追蹤實際視覺欄寬） */
void mvwgetstring(WINDOW* win, int y, int x, int max_len,
                  unsigned char* str_buf, int mode) {
  if (win == NULL || str_buf == NULL || max_len <= 0) return;

  keypad(win, TRUE);
  meta(win, TRUE);

  int org_x = x;
  int raw_len = (int)strlen((char*)str_buf);
  /* 若初始字串超過 max_len，沿 UTF-8 字元邊界安全截斷 */
  int byte_len = 0;
  int char_count = 0;
  while (byte_len < raw_len) {
    int next_pos = utf8_next_char_offset((const char*)str_buf, raw_len, byte_len);
    if (next_pos > max_len) break;
    byte_len = next_pos;
    char_count++;
  }
  str_buf[byte_len] = '\0';

  int cur_x = org_x;
  if (mode == 0) {
    /* 密碼隱藏模式：每個 UTF-8 字元顯示 1 個星號 */
    wmove(win, y, org_x);
    for (int i = 0; i < char_count; i++) {
      waddch(win, '*');
    }
    cur_x = org_x + char_count;
  } else {
    wmvaddstr(win, y, org_x, (char*)str_buf);
    cur_x = org_x + utf8_str_display_width((const char*)str_buf, byte_len);
  }
  wmove(win, y, cur_x);
  wrefresh(win);

  while (1) {
    int ch = my_getch();
    switch (ch) {
      case KEY_UP:
      case KEY_DOWN:
      case KEY_LEFT:
      case KEY_RIGHT:
        break;
      case BACKSPACE:
      case KEY_BACKSPACE: /* ncurses */
      case CTRL_H:
        if (byte_len > 0) {
          int prev_byte = utf8_prev_char_offset((const char*)str_buf, byte_len);
          int del_bytes = byte_len - prev_byte;
          int erase_width =
              (mode == 0)
                  ? 1
                  : utf8_char_display_width((const char*)str_buf + prev_byte,
                                            del_bytes);
          str_buf[prev_byte] = '\0';
          byte_len = prev_byte;
          cur_x -= erase_width;
          if (cur_x < org_x) cur_x = org_x;
          wmove(win, y, cur_x);
          for (int i = 0; i < erase_width; i++) {
            waddch(win, ' ');
          }
          wmove(win, y, cur_x);
          wrefresh(win);
        }
        break;
      case CTRL_U:
        wmove(win, y, org_x);
        for (int i = 0; i < cur_x - org_x; i++) {
          waddch(win, ' ');
        }
        wmove(win, y, org_x);
        str_buf[0] = '\0';
        byte_len = 0;
        cur_x = org_x;
        wrefresh(win);
        break;
      case KEY_ENTER:
      case ENTER:
        return;
      default: {
        /* 忽略未處理的控制字元與 ncurses 特殊功能鍵 */
        if (ch < 0x20 || ch > 0xFF) break;

        unsigned char seq[5];
        int seq_len = 0;
        if (ch < 0x80) {
          seq[0] = (unsigned char)ch;
          seq_len = 1;
        } else {
          int expected = utf8_expected_len((unsigned char)ch);
          if (expected < 2) break;
          seq[0] = (unsigned char)ch;
          seq_len = 1;
          bool valid_seq = true;
          while (seq_len < expected) {
            int next_byte = my_getch();
            if (next_byte < 0x80 || next_byte > 0xFF ||
                ((next_byte & 0xC0) != 0x80)) {
              valid_seq = false;
              break;
            }
            seq[seq_len++] = (unsigned char)next_byte;
          }
          if (!valid_seq) break;
        }
        seq[seq_len] = '\0';

        /* 確保完整 UTF-8 字元不會超出 max_len 緩衝區上限 */
        if (byte_len + seq_len > max_len) break;

        memmove(str_buf + byte_len, seq, (size_t)seq_len);
        byte_len += seq_len;
        str_buf[byte_len] = '\0';

        if (mode == 0) {
          mvwaddstr(win, y, cur_x, "*");
          cur_x += 1;
        } else {
          int char_width = utf8_char_display_width((const char*)seq, seq_len);
          mvwaddstr(win, y, cur_x, (char*)seq);
          cur_x += char_width;
        }
        wmove(win, y, cur_x);
        wrefresh(win);
        break;
      }
    }
  }
}

void broadcast_game_result(int winner_sit, int loser_sit, const char* tai_str,
                           long* money_diff) {
  cJSON *root, *cards, *player_node, *card_array, *out_card_array,
      *out_card_group, *moneys_array, *money_node;
  char msg_buf[16];

  if (current_match_id[0] == '\0') return;

  root = cJSON_CreateObject();

  if (winner_sit >= 1 && winner_sit <= 4) {
    int win_id = table[winner_sit];
    int lose_id = (loser_sit >= 1 && loser_sit <= 4) ? table[loser_sit] : 0;
    const char* winner_name =
        (win_id >= 0 && win_id < MAX_PLAYER) ? player[win_id].name : "";
    const char* owner_name =
        (lose_id >= 0 && lose_id < MAX_PLAYER) ? player[lose_id].name : "";
    /* 同時輸出標準欄位 winner 與舊版相容欄位 winer */
    cJSON_AddStringToObject(root, "winner", winner_name);
    cJSON_AddStringToObject(root, "winer", winner_name);
    cJSON_AddStringToObject(root, "card_owner", owner_name);
  } else {
    /* 流局：winner 與舊版相容欄位 winer 均寫入空字串 */
    cJSON_AddStringToObject(root, "winner", "");
    cJSON_AddStringToObject(root, "winer", "");
    cJSON_AddStringToObject(root, "card_owner", "");
    cJSON_AddBoolToObject(root, "is_draw", 1);
  }

  cards = cJSON_CreateObject();
  cJSON_AddItemToObject(root, "cards", cards);

  for (int sitInd = 1; sitInd <= 4; ++sitInd) {
    int pid = table[sitInd];
    const char* pname =
        (pid >= 0 && pid < MAX_PLAYER) ? player[pid].name : "";
    player_node = cJSON_CreateObject();
    cJSON_AddItemToObject(cards, pname, player_node);

    snprintf(msg_buf, sizeof(msg_buf), "%d", sitInd);
    cJSON_AddStringToObject(player_node, "ind", msg_buf);

    /* 手牌陣列 */
    card_array = cJSON_CreateArray();
    for (int i = 0; i < pool[sitInd].num; i++) {
      cJSON_AddItemToArray(card_array,
                           cJSON_CreateNumber(pool[sitInd].card[i]));
    }
    cJSON_AddItemToObject(player_node, "card", card_array);

    /* 副露牌組陣列 */
    out_card_array = cJSON_CreateArray();
    for (int i = 0; i < pool[sitInd].out_card_index; i++) {
      out_card_group = cJSON_CreateArray();
      for (int m = 1; m < 6; m++) {
        cJSON_AddItemToArray(out_card_group,
                             cJSON_CreateNumber(pool[sitInd].out_card[i][m]));
      }
      cJSON_AddItemToArray(out_card_array, out_card_group);
    }
    cJSON_AddItemToObject(player_node, "out_card", out_card_array);
  }

  if (tai_str) {
    cJSON_AddStringToObject(root, "tais", tai_str);
  } else {
    cJSON_AddStringToObject(root, "tais", "Draw");
  }

  cJSON_AddNumberToObject(root, "cont_win", info.cont_dealer);
  cJSON_AddNumberToObject(root, "cont_tai", info.cont_dealer * 2);
  cJSON_AddNumberToObject(root, "count_win", info.cont_dealer);
  cJSON_AddNumberToObject(root, "count_tai", info.cont_dealer * 2);

  int dealer_id =
      (info.dealer >= 1 && info.dealer <= 4) ? table[info.dealer] : 0;
  const char* dealer_name =
      (dealer_id >= 0 && dealer_id < MAX_PLAYER) ? player[dealer_id].name : "";
  if (winner_sit >= 1 && winner_sit <= 4) {
    if ((winner_sit == loser_sit && winner_sit != info.dealer) ||
        (winner_sit != loser_sit && loser_sit == info.dealer)) {
      cJSON_AddNumberToObject(root, "is_dealer", 1);
      cJSON_AddStringToObject(root, "dealer", dealer_name);
    }
  } else {
    /* 流局時仍保留莊家資訊供統計查詢 */
    cJSON_AddStringToObject(root, "dealer", dealer_name);
  }

  cJSON_AddNumberToObject(root, "base_value", info.base_value);
  cJSON_AddNumberToObject(root, "tai_value", info.tai_value);

  moneys_array = cJSON_CreateArray();
  for (int i = 1; i <= 4; i++) {
    if (table[i] > 0 && table[i] < MAX_PLAYER) {
      money_node = cJSON_CreateObject();
      cJSON_AddStringToObject(money_node, "name", player[table[i]].name);
      cJSON_AddNumberToObject(money_node, "now_money", player[table[i]].money);
      cJSON_AddNumberToObject(money_node, "change_money",
                              money_diff ? money_diff[i] : 0);
      cJSON_AddItemToArray(moneys_array, money_node);
    }
  }
  cJSON_AddItemToObject(root, "moneys", moneys_array);
  cJSON_AddNumberToObject(root, "time", (double)time(NULL) * 1000.0);
  if (current_match_id[0] != '\0') {
    cJSON_AddStringToObject(root, "match_id", current_match_id);
  }

  send_json(gps_sockfd, MSG_GAME_RECORD, root);
}
