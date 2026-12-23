#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include "input.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#include "mjdef.h"

#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif

#include "misc.h"
#include "protocol.h"
#include "protocol_def.h"
#include "qkmj.h"

extern void record_discard(int sit, int card);
int my_getch();

/* 對話輸入列在 talk_buf 中的位元組游標偏移（talk_x 保留為視覺終端欄數） */
static int talk_cursor_byte = 0;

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

/* 計算 buf[0..byte_len) 在終端機上的顯示欄寬（失敗時退回位元組數） */
static int utf8_prefix_width(const char* buf, int byte_len) {
  if (buf == NULL || byte_len <= 0) return 0;
  if (byte_len >= (int)sizeof(talk_buf)) {
    byte_len = (int)sizeof(talk_buf) - 1;
  }
  char prefix[sizeof(talk_buf)];
  memmove(prefix, buf, (size_t)byte_len);
  prefix[byte_len] = '\0';

  wchar_t wbuf[sizeof(talk_buf)];
  size_t wlen = mbstowcs(wbuf, prefix, sizeof(talk_buf));
  if (wlen == (size_t)-1) {
    return byte_len;
  }
  int width = wcswidth(wbuf, wlen);
  return (width >= 0) ? width : byte_len;
}

/* 取得對話輸入列可容納的最大視覺欄寬（保留 1 欄供游標停留） */
static int get_talk_max_cols(void) {
  int max_cols = talk_right - talk_left;
  if (inputwin != NULL) {
    int win_cols = getmaxx(inputwin);
    if (win_cols > 0 && win_cols < max_cols) {
      max_cols = win_cols;
    }
  }
  return (max_cols > 1) ? (max_cols - 1) : 0;
}

/* 同步並夾限位元組游標與視覺欄游標，防止外部清除 talk_buf 後狀態失準 */
static void sync_talk_cursor(void) {
  talk_buf[sizeof(talk_buf) - 1] = '\0';
  talk_buf_count = (int)strlen(talk_buf);
  if (talk_buf_count == 0) {
    talk_cursor_byte = 0;
    talk_x = 0;
    return;
  }
  if (talk_cursor_byte < 0) {
    talk_cursor_byte = 0;
  } else if (talk_cursor_byte > talk_buf_count) {
    talk_cursor_byte = talk_buf_count;
  }
  while (talk_cursor_byte > 0 &&
         (((unsigned char)talk_buf[talk_cursor_byte] & 0xC0) == 0x80)) {
    talk_cursor_byte--;
  }
  talk_x = utf8_prefix_width(talk_buf, talk_cursor_byte);
}

/* 重繪對話輸入列並將游標精準移至 UTF-8 視覺欄位置 */
static void redraw_talk_line(void) {
  talk_x = utf8_prefix_width(talk_buf, talk_cursor_byte);
  if (inputwin != NULL) {
    werase(inputwin);
    mvwaddstr(inputwin, talk_y, 0, talk_buf);
    wmove(inputwin, talk_y, talk_x);
    wrefresh(inputwin);
  }
}

/* 由歷史紀錄載入對話內容，依完整 UTF-8 字元與視覺欄寬安全截斷 */
static void load_talk_from_history(const char* src) {
  int max_cols = get_talk_max_cols();
  int max_bytes = (int)sizeof(talk_buf) - 1;
  int src_len = (src != NULL) ? (int)strlen(src) : 0;
  int out_len = 0;
  int cur_width = 0;
  int pos = 0;

  while (pos < src_len) {
    int next_pos = utf8_next_char_offset(src, src_len, pos);
    int char_bytes = next_pos - pos;
    if (out_len + char_bytes > max_bytes) break;
    int char_width = utf8_prefix_width(src + pos, char_bytes);
    if (cur_width + char_width > max_cols) break;
    memmove(talk_buf + out_len, src + pos, (size_t)char_bytes);
    out_len += char_bytes;
    cur_width += char_width;
    pos = next_pos;
  }
  talk_buf[out_len] = '\0';
  talk_buf_count = out_len;
  talk_cursor_byte = out_len;
  redraw_talk_line();
}

void action_throw_card(int index) {
  play_mode = WAIT_CARD;
  in_kang = 0;
  getting_card = 0;
  pool[my_sit].first_round = 0;

  if (in_join) {
    /* 401 MSG_THROW_CARD */
    cJSON* payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "card", pool[my_sit].card[index]);
    send_json(table_sockfd, MSG_THROW_CARD, payload);

    send_game_log("Throw", pool[my_sit].card[index], NULL);

    current_id = my_id;
    current_card = pool[my_sit].card[index];
  } else if (in_serv) {
    /* need not to check card for itself */
    pool[my_sit].time += thinktime();
    display_time(my_sit);

    /* 312 MSG_TIME */
    cJSON* payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "sit", my_sit);
    cJSON_AddNumberToObject(payload, "time", pool[my_sit].time);
    for (int i = 2; i < MAX_PLAYER; i++) {
      if (player[i].in_table && i != 1) {
        send_json(player[i].sockfd, MSG_TIME, cJSON_Duplicate(payload, 1));
      }
    }
    cJSON_Delete(payload);

    /* 314 MSG_SHOW_NEW_CARD */
    payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "sit", my_sit);
    cJSON_AddNumberToObject(payload, "mode", 3);
    for (int i = 2; i < MAX_PLAYER; i++) {
      if (player[i].in_table && i != 1) {
        send_json(player[i].sockfd, MSG_SHOW_NEW_CARD,
                  cJSON_Duplicate(payload, 1));
      }
    }
    cJSON_Delete(payload);

    /* 402 MSG_CARD_THROWN */
    payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "user_id", 1); /* 1 is me (server) */
    cJSON_AddNumberToObject(payload, "card", pool[my_sit].card[index]);
    for (int i = 2; i < MAX_PLAYER; i++) {
      if (player[i].in_table && i != 1) {
        send_json(player[i].sockfd, MSG_CARD_THROWN,
                  cJSON_Duplicate(payload, 1));
      }
    }
    cJSON_Delete(payload);

    send_game_log("Throw", pool[my_sit].card[index], NULL);

    current_card = pool[my_sit].card[index];
    for (int i = 1; i <= 4; i++) {
      if (table[i] > 1) { /* clients */
        check_card(i, current_card);
      }
    }
    for (int i = 1; i <= 4; i++) {
      if (table[i] > 1) {
        for (int j = 1; j < check_number; j++) {
          if (check_flag[i][j]) {
            /* 501 MSG_CHECK_CARD */
            payload = cJSON_CreateObject();
            cJSON_AddNumberToObject(payload, "eat", check_flag[i][1]);
            cJSON_AddNumberToObject(payload, "pong", check_flag[i][2]);
            cJSON_AddNumberToObject(payload, "kang", check_flag[i][3]);
            cJSON_AddNumberToObject(payload, "win", check_flag[i][4]);
            send_json(player[table[i]].sockfd, MSG_CHECK_CARD, payload);

            in_check[i] = 1;
            break;
          } else {
            in_check[i] = 0;
          }
        }
      }
    }
    in_check[my_sit] = 0;
    check_on = 1;
    current_id = 1;
    send_card_on = 0;
    next_player_on = 0;
  }
  int thrown_card = pool[my_sit].card[index];
  /* 記錄自家捨牌以供 AI 狀態序列化與捨牌歷史追蹤 */
  record_discard(my_sit, thrown_card);
  throw_card(thrown_card);
  show_cardmsg(my_sit, thrown_card);
  pool[my_sit].card[index] = pool[my_sit].card[pool[my_sit].num];
  current_item = pool[my_sit].num;
  pos_x = INDEX_X + 16 * 2 + 1;
  play_mode = WAIT_CARD;
  show_card(20, pos_x, INDEX_Y + 1, 1);
  sort_card(0);
  wrefresh(stdscr);
  return_cursor();
}

void action_draw_card() {
  int card;
  play_mode = WAIT_CARD;
  if (in_join) {
    /* 313 MSG_REQUEST_CARD */
    send_json(table_sockfd, MSG_REQUEST_CARD, NULL);
  } else {
    card = mj[card_point++];
    current_card = card;
    show_num(2, 70, 144 - card_point - 16, 2);
    /* change turn */
    card_owner = my_sit;

    /* 305 MSG_CARD_OWNER */
    cJSON* payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "sit", my_sit);
    for (int i = 2; i < MAX_PLAYER; i++) {
      if (player[i].in_table && i != 1) {
        send_json(player[i].sockfd, MSG_CARD_OWNER,
                  cJSON_Duplicate(payload, 1));
      }
    }
    cJSON_Delete(payload);

    /* show new cardback */
    /* 314 MSG_SHOW_NEW_CARD */
    payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "sit", my_sit);
    cJSON_AddNumberToObject(payload, "mode", 2);
    for (int i = 2; i < MAX_PLAYER; i++) {
      if (player[i].in_table && i != 1) {
        send_json(player[i].sockfd, MSG_SHOW_NEW_CARD,
                  cJSON_Duplicate(payload, 1));
      }
    }
    cJSON_Delete(payload);

    /* change card number */
    /* 306 MSG_CARD_POINT */
    payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "count", card_point);
    for (int i = 2; i < MAX_PLAYER; i++) {
      if (player[i].in_table && i != 1) {
        send_json(player[i].sockfd, MSG_CARD_POINT,
                  cJSON_Duplicate(payload, 1));
      }
    }
    cJSON_Delete(payload);

    /* 取得新牌並處理補花 */
    process_new_card(my_sit, card);
    if (play_mode == GET_CARD) {
      /* 摸到花牌待補牌，略過本次槓/胡判斷 */
      gettimeofday(&before, NULL);
      return;
    }
    clear_check_flag(my_sit);
    check_flag[my_sit][3] = check_kang(my_sit, card);
    check_flag[my_sit][4] = check_make(my_sit, card, 0);
    in_check[my_sit] = 0;
    for (int i = 1; i < check_number; i++) {
      if (check_flag[my_sit][i]) {
        getting_card = 1;
        in_check[my_sit] = 1;
        check_on = 1;
        init_check_mode();
        break;
      }
    }
    gettimeofday(&before, NULL);
  }
}

/* 確認吃/碰/槓/胡選項（消除 goto 並支援快捷鍵與 Enter 共用） */
static void handle_check_confirm(int* eat_count, int* current_eat,
                                 int eat_pool[5]) {
  char msg_buf[255];

  if (current_check && !check_flag[my_sit][current_check]) return;
  for (int i = 0; i < check_number; i++) {
    wmvaddstr(stdscr, org_check_y + 1, org_check_x + i * 3, "  ");
    wrefresh(stdscr);
    wmvaddstr(stdscr, org_check_y + 1, org_check_x + i * 3, check_name[i]);
    wrefresh(stdscr);
  }
  show_cardmsg(0, 0);
  if (current_check == EAT) {
    int m = 0;
    eat_pool[m] = 0;
    if (current_card % 10 >= 3 &&
        search_card(my_sit, current_card - 2) >= 0 &&
        search_card(my_sit, current_card - 1) >= 0) {
      eat_pool[m++] = current_card - 2;
    }
    if (current_card % 10 >= 2 && current_card % 10 <= 8 &&
        search_card(my_sit, current_card - 1) >= 0 &&
        search_card(my_sit, current_card + 1) >= 0) {
      eat_pool[m++] = current_card - 1;
    }
    if (current_card % 10 <= 7 &&
        search_card(my_sit, current_card + 1) >= 0 &&
        search_card(my_sit, current_card + 2) >= 0) {
      eat_pool[m++] = current_card;
    }
    eat_pool[m] = 0;
    *eat_count = m;
    if (m > 1) {
      input_mode = EAT_MODE;
      /* 顯示多種吃牌組合供玩家選擇 */
      wmvaddstr(stdscr, 15, 58, "┌───────┐");
      wmvaddstr(stdscr, 16, 58, "│              │");
      wmvaddstr(stdscr, 17, 58, "└───────┘");
      for (int i = 0; i < m; i++) {
        if (eat_pool[i]) {
          snprintf(msg_buf, sizeof(msg_buf), "%d%d%d", eat_pool[i] % 10,
                   eat_pool[i] % 10 + 1, eat_pool[i] % 10 + 2);
          wmvaddstr(stdscr, org_eat_y, org_eat_x + i * 4, msg_buf);
        }
      }
      *current_eat = 0;
      eat_x = org_eat_x;
      eat_y = org_eat_y;
      return_cursor();
    } else if (m == 1) {
      int eat_action = current_card - eat_pool[0] + 7;
      write_check(eat_action);
      input_mode = PLAY_MODE;
      return_cursor();
    } else {
      write_check(0);
      input_mode = PLAY_MODE;
      return_cursor();
    }
  } else {
    write_check(current_check);
    input_mode = PLAY_MODE;
    return_cursor();
  }
}

/* 確認吃牌組合並送出動作 */
static void handle_eat_confirm(int current_eat, const int eat_pool[5]) {
  input_mode = PLAY_MODE;
  int eat_action = current_card - eat_pool[current_eat] + 7;
  write_check(eat_action);
  show_cardmsg(0, 0);
}

/* 處理 TALK_MODE 下的 UTF-8 游標移動、刪除、歷史紀錄與多位元組輸入 */
static void handle_talk_key(int key) {
  sync_talk_cursor();

  switch (key) {
    case 0:
      break;
    case TAB:
      if (screen_mode == PLAYING_SCREEN_MODE) {
        input_mode = current_mode;
        return_cursor();
      }
      break;
    case KEY_LEFT:
      if (talk_cursor_byte == 0) break;
      talk_cursor_byte = utf8_prev_char_offset(talk_buf, talk_cursor_byte);
      talk_x = utf8_prefix_width(talk_buf, talk_cursor_byte);
      return_cursor();
      break;
    case KEY_RIGHT:
      if (talk_cursor_byte >= talk_buf_count) break;
      talk_cursor_byte =
          utf8_next_char_offset(talk_buf, talk_buf_count, talk_cursor_byte);
      talk_x = utf8_prefix_width(talk_buf, talk_cursor_byte);
      return_cursor();
      break;
    case CTRL_P:
    case KEY_UP:
      if (h_point == h_head) break;
      h_point = (h_point + HISTORY_SIZE - 1) % HISTORY_SIZE;
      load_talk_from_history(history[h_point]);
      break;
    case CTRL_N:
    case KEY_DOWN:
      if (h_point == h_tail) break;
      h_point = (h_point + 1) % HISTORY_SIZE;
      load_talk_from_history(history[h_point]);
      break;
    case CTRL_A:
    case KEY_HOME:
      talk_cursor_byte = 0;
      talk_x = 0;
      return_cursor();
      break;
    case CTRL_E:
    case KEY_END:
      talk_cursor_byte = talk_buf_count;
      talk_x = utf8_prefix_width(talk_buf, talk_cursor_byte);
      return_cursor();
      break;
    case CTRL_D:
    case KEY_DC: {
      if (talk_cursor_byte >= talk_buf_count) break;
      int next_byte =
          utf8_next_char_offset(talk_buf, talk_buf_count, talk_cursor_byte);
      int del_len = next_byte - talk_cursor_byte;
      memmove(talk_buf + talk_cursor_byte, talk_buf + next_byte,
              (size_t)(talk_buf_count - next_byte + 1));
      talk_buf_count -= del_len;
      snprintf(history[h_tail], sizeof(history[h_tail]), "%s", talk_buf);
      redraw_talk_line();
      break;
    }
    case CTRL_H:
    case BACKSPACE:
    case KEY_BACKSPACE: /* ncurses */ {
      if (talk_cursor_byte == 0) break;
      int prev_byte = utf8_prev_char_offset(talk_buf, talk_cursor_byte);
      int del_len = talk_cursor_byte - prev_byte;
      memmove(talk_buf + prev_byte, talk_buf + talk_cursor_byte,
              (size_t)(talk_buf_count - talk_cursor_byte + 1));
      talk_buf_count -= del_len;
      talk_cursor_byte = prev_byte;
      snprintf(history[h_tail], sizeof(history[h_tail]), "%s", talk_buf);
      redraw_talk_line();
      break;
    }
    case KEY_ENTER:
    case ENTER: /* 送出對話或指令 */
      if (talk_buf_count == 0) break;
      snprintf(history[h_tail], sizeof(history[h_tail]), "%s", talk_buf);
      command_parser(talk_buf);
      h_tail = (h_tail + 1) % HISTORY_SIZE;
      history[h_tail][0] = '\0';
      if (h_tail == h_head) h_head = (h_head + 1) % HISTORY_SIZE;
      h_point = h_tail;
      clear_input_line();
      talk_cursor_byte = 0;
      talk_x = 0;
      return_cursor();
      break;
    case CTRL_U:
      clear_input_line();
      talk_cursor_byte = 0;
      break;
    case CTRL_J:
    case CTRL_K:
    case CTRL_G:
      break;
    case CTRL_L:
      redraw_screen();
      break;
    default: {
      /* 忽略未處理的控制字元與 ncurses 特殊功能鍵 */
      if (key < 0x20 || key > 0xFF) break;

      unsigned char utf8_seq[5];
      int seq_len = 0;
      if (key < 0x80) {
        utf8_seq[0] = (unsigned char)key;
        seq_len = 1;
      } else {
        int expected = utf8_expected_len((unsigned char)key);
        if (expected < 2) break;
        utf8_seq[0] = (unsigned char)key;
        seq_len = 1;
        bool valid_seq = true;
        while (seq_len < expected) {
          int next_byte = my_getch();
          if (next_byte < 0x80 || next_byte > 0xFF ||
              ((next_byte & 0xC0) != 0x80)) {
            if (next_byte >= 0) {
              ungetch(next_byte);
            }
            valid_seq = false;
            break;
          }
          utf8_seq[seq_len++] = (unsigned char)next_byte;
        }
        if (!valid_seq) break;
      }
      utf8_seq[seq_len] = '\0';

      /* 同時檢查位元組緩衝區容量與終端視覺欄寬上限 */
      if (talk_buf_count + seq_len >= (int)sizeof(talk_buf)) break;
      int max_cols = get_talk_max_cols();
      int cur_width = utf8_prefix_width(talk_buf, talk_buf_count);
      int add_width = utf8_prefix_width((const char*)utf8_seq, seq_len);
      if (cur_width + add_width > max_cols) break;

      memmove(talk_buf + talk_cursor_byte + seq_len,
              talk_buf + talk_cursor_byte,
              (size_t)(talk_buf_count - talk_cursor_byte + 1));
      memmove(talk_buf + talk_cursor_byte, utf8_seq, (size_t)seq_len);
      talk_buf_count += seq_len;
      talk_cursor_byte += seq_len;
      snprintf(history[h_tail], sizeof(history[h_tail]), "%s", talk_buf);
      redraw_talk_line();
      break;
    }
  }
}

void process_key() {
  int key;
  static int m, current_eat;
  static int eat_pool[5];
  char card;

  while (Check_for_data(0)) {
    key = my_getch();
    /* ---------  PLAY_MODE  ------------ */
    if (input_mode == PLAY_MODE) {
      if (key >= 'a' && key <= 'a' + pool[my_sit].num) {
        if (play_mode == THROW_CARD) {
          current_item = key - 'a';
          return_cursor();
          action_throw_card(current_item);
          continue;
        }
      }
      switch (key) {
        case 0:
          break;
        case TAB:
          input_mode = TALK_MODE;
          current_mode = PLAY_MODE;
          return_cursor();
          break;
        case '3':
          break;
        case ',':
        case KEY_LEFT:
          if (play_mode != THROW_CARD) break;
          current_item--;
          if (current_item == -1) current_item = pool[my_sit].num;
          pos_x = INDEX_X + (16 - pool[my_sit].num + current_item) * 2;
          if (current_item == pool[my_sit].num) pos_x++;
          return_cursor();
          break;
        case '.':
        case KEY_RIGHT:
          if (play_mode != THROW_CARD) break;
          current_item++;
          if (current_item == pool[my_sit].num + 1) current_item = 0;
          pos_x = INDEX_X + (16 - pool[my_sit].num + current_item) * 2;
          if (current_item == pool[my_sit].num) pos_x++;
          return_cursor();
          break;
        case '`':
          if (!cheat_mode) break;
          if (play_mode == THROW_CARD) {
            if (in_join) {
            } else if (in_serv) {
              card_index--;
              if (card_index < card_point) card_index = 143;
              card = mj[card_index];
              change_card(current_item, card);
              mj[card_index] = pool[my_sit].card[current_item];
              return_cursor();
            }
          }
          break;
        case CTRL_L:
          redraw_screen();
          break;
        case KEY_ENTER:
        case ENTER:
        case SPACE:
          if (play_mode == GET_CARD) {
            action_draw_card();
            break;
          } else if (play_mode == THROW_CARD) {
            action_throw_card(current_item);
            break;
          } else {
            break;
          }
        default:
          break;
      }
    } else if (input_mode == CHECK_MODE) {
      if (key >= '0' && key <= '0' + check_number - 1) {
        current_check = key - '0';
        check_x = org_check_x + current_check * 3;
        return_cursor();
        handle_check_confirm(&m, &current_eat, eat_pool);
        continue;
      }
      switch (key) {
        case 0:
          break;
        case TAB:
          input_mode = TALK_MODE;
          current_mode = CHECK_MODE;
          return_cursor();
          break;
        case CTRL_L:
          redraw_screen();
          break;
        case ',':
        case KEY_LEFT:
          current_check--;
          if (current_check == -1) current_check = check_number - 1;
          check_x = org_check_x + current_check * 3;
          return_cursor();
          break;
        case '.':
        case KEY_RIGHT:
          current_check++;
          if (current_check == check_number) current_check = 0;
          check_x = org_check_x + current_check * 3;
          return_cursor();
          break;
        case KEY_ENTER:
        case ENTER:
        case SPACE:
          handle_check_confirm(&m, &current_eat, eat_pool);
          break;
        default:
          break;
      }
    } else if (input_mode == EAT_MODE) {
      /* --------- CHOOSE_EAT  ------------ */
      bool quick_matched = false;
      for (int i = 0; i < m; i++) {
        if (key == '0' + eat_pool[i] % 10) {
          current_eat = i;
          handle_eat_confirm(current_eat, eat_pool);
          quick_matched = true;
          break;
        }
      }
      if (quick_matched) continue;
      switch (key) {
        case TAB:
          input_mode = TALK_MODE;
          current_mode = EAT_MODE;
          return_cursor();
          break;
        case ',':
        case KEY_LEFT:
          if (current_eat <= 0) break;
          current_eat--;
          eat_x -= 4;
          return_cursor();
          break;
        case '.':
        case KEY_RIGHT:
          if (current_eat >= m - 1) break;
          current_eat++;
          eat_x += 4;
          return_cursor();
          break;
        case CTRL_L:
          redraw_screen();
          break;
        case KEY_ENTER:
        case ENTER:
        case SPACE:
          handle_eat_confirm(current_eat, eat_pool);
          break;
        default:
          break;
      }
    } else if (input_mode == TALK_MODE) {
      /* ---------  TALK_MODE  ------------ */
      handle_talk_key(key);
    }
  }
}

int my_getch() {
  int i;
  static int l = 0;
  while (1) {
    i = getch();
    if ((i == 10 && l == ENTER) || (i == ENTER && l == 10)) {
      l = 0;
      continue;
    }
    break;
  }
  if (i == 10 || i == ENTER) {
    l = i;
    return ENTER;
  }
  l = 0;
  if (i == -1) leave();
  /* telnet ESCAPE(\033) */
  switch (i) {
    case ESCAPE:
      my_getch(); /* bypass [ */
      switch (my_getch()) {
        case 'A':
          i = KEY_UP;
          break;
        case 'B':
          i = KEY_DOWN;
          break;
        case 'C':
          i = KEY_RIGHT;
          break;
        case 'D':
          i = KEY_LEFT;
          break;
      }
      break;
    default:
      break;
  }
  return i;
}