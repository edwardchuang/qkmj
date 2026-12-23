#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <locale.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "mjdef.h"

#include "input.h"
#include "protocol.h"
#include "protocol_def.h"
#include "qkmj.h"
#include "socket.h"
#include "ai_client.h"

#ifndef GIT_HASH
#define GIT_HASH "unknown"
#endif

/* 於起始畫面顯示本機所有非迴環 IPv4 位址 */
void display_local_ips() {
  struct ifaddrs *ifaddr, *ifa;
  char host[NI_MAXHOST];
  char msg[256];

  if (getifaddrs(&ifaddr) == -1) return;

  for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
    if (ifa->ifa_addr == NULL || ifa->ifa_addr->sa_family != AF_INET) continue;
    if (ifa->ifa_flags & IFF_LOOPBACK) continue;

    if (getnameinfo(ifa->ifa_addr, sizeof(struct sockaddr_in), host, NI_MAXHOST,
                    NULL, 0, NI_NUMERICHOST) == 0) {
      snprintf(msg, sizeof(msg), "本機 IP (%.32s): %.64s", ifa->ifa_name, host);
      display_comment(msg);
    }
  }
  freeifaddrs(ifaddr);
}

/* 全域變數 */
fd_set rfds, afds;
int nfds;
char GPS_IP[50];
int GPS_PORT;
char my_username[20];
char my_address[70];
int PLAYER_NUM = 4;
char QKMJ_VERSION[] = "200";
char menu_item[25][10] = {"  ", "A ", "B ", "C ", "D ", "E ", "F ",
                          "G ", "H ", "I ", "J ", "K ", "L ", "M ",
                          "N ", "O ", "P ", "Q ", "R ", "  "};
char number_item[30][10] = {"０", "１", "２", "３", "４", "５", "６",
                            "７", "８", "９", "10", "11", "12", "13",
                            "14", "15", "16", "17", "18", "19", "20"};
char mj_item[100][10] = {
    "＊＊", "一萬", "二萬", "三萬", "四萬", "五萬", "六萬", "七萬", "八萬",
    "九萬", "摸牌", "一索", "二索", "三索", "四索", "五索", "六索", "七索",
    "八索", "九索", "    ", "一筒", "二筒", "三筒", "四筒", "五筒", "六筒",
    "七筒", "八筒", "九筒", "▉▉",   "東風", "南風", "西風", "北風", "    ",
    "    ", "    ", "    ", "    ", "▇▇",   "紅中", "白板", "青發", "    ",
    "    ", "    ", "    ", "    ", "    ", "    ", "春１", "夏２", "秋３",
    "冬４", "梅１", "蘭２", "菊３", "竹４"};
struct tai_type tai[100] = {
    {"莊家", 1, 0},      {"門清", 1, 0},     {"自摸", 1, 0},
    {"斷么九", 1, 0},    {"一杯口", 1, 0},   {"槓上開花", 1, 0},
    {"海底摸月", 1, 0},  {"河底撈魚", 1, 0}, {"搶槓", 1, 0},
    {"東風", 1, 0},      {"南風", 1, 0},     {"西風", 1, 0},
    {"北風", 1, 0},      {"紅中", 1, 0},     {"白板", 1, 0},
    {"青發", 1, 0},      {"花牌", 1, 0},     {"東風東", 2, 0},
    {"南風南", 2, 0},    {"西風西", 2, 0},   {"北風北", 2, 0},
    {"春夏秋冬", 2, 0},  {"梅蘭菊竹", 2, 0}, {"全求人", 2, 0},
    {"平胡", 2, 0},      {"混全帶么", 2, 0}, {"三色同順", 2, 0},
    {"一條龍", 2, 0},    {"二杯口", 2, 0},   {"三暗刻", 2, 0},
    {"三槓子", 2, 0},    {"三色同刻", 2, 0}, {"門清自摸", 3, 0},
    {"碰碰胡", 4, 0},    {"混一色", 4, 0},   {"純全帶么", 4, 0},
    {"混老頭", 4, 0},    {"小三元", 4, 0},   {"四暗刻", 6, 0},
    {"四槓子", 6, 0},    {"大三元", 8, 0},   {"小四喜", 8, 0},
    {"清一色", 8, 0},    {"字一色", 8, 0},   {"七搶一", 8, 0},
    {"五暗刻", 8, 0},    {"清老頭", 8, 0},   {"大四喜", 16, 0},
    {"八仙過海", 16, 0}, {"天胡", 16, 0},    {"地胡", 16, 0},
    {"人胡", 16, 0},     {"連  拉  ", 2, 0}};
struct card_comb_type card_comb[20];
int comb_num;
char mj[150];
char sit_name[5][10] = {"  ", "東", "南", "西", "北"};
char check_name[7][10] = {"無", "吃", "碰", "槓", "胡", "聽"};

int SERV_PORT = DEFAULT_SERV_PORT;
int set_beep;
int pass_login;
int pass_count;
int current_item;
int card_in_pool[5];
int pos_x, pos_y;
int current_check;
int check_number;
int check_x, check_y;
int eat_x, eat_y;
int card_count = 0;
int card_point;
int card_index;
int gps_sockfd = -1, serv_sockfd = -1, table_sockfd = -1;
int in_serv, in_join;
char talk_buf[255] = "\0";
int talk_buf_count = 0;
char history[HISTORY_SIZE + 1][255];
int h_head, h_tail, h_point;
int talk_x, talk_y;
int talk_left, talk_right;
int comment_x, comment_y;
int comment_left, comment_right, comment_bottom, comment_up;
char comment_lines[24][255];
int talk_mode;
int play_mode;
int screen_mode;
unsigned char key_buf[255];
char wait_hit[5];
int waiting;
unsigned char* str;
int key_num;
int input_mode;
int current_mode;
unsigned char cmd_argv[40][100];
int arglenv[40];
int narg;
int my_id;
int my_sit;
long my_money;
unsigned int my_gps_id;
unsigned char my_name[50];
unsigned char my_pass[10];
unsigned char my_note[255];
char current_match_id[64] = "";
int move_serial = 0;
struct ask_mode_info ask;
struct player_info player[MAX_PLAYER];
struct pool_info pool[5];
struct table_info info;
struct timeval before, after;
int table[5];
int new_client;
char new_client_name[30];
long new_client_money;
unsigned int new_client_id;
int player_num;
WINDOW *commentwin, *inputwin, *global_win, *playing_win;
int turn;
int card_owner;
int in_kang;
int current_id;
int current_card;
int in_play;
int on_seat;
int player_in_table;
int check_flag[5][8], check_on, in_check[6], check_for[6];
int go_to_check;
int send_card_on;
int send_card_request;
int getting_card;
int next_player_on;
int next_player_request;
int color = 1;
int cheat_mode = 0;
char table_card[6][17];

/* 廣播 JSON 封包給桌內所有非 exclude_id 的連線玩家（不接管 payload 所有權） */
static void broadcast_table_json(int exclude_id, int msg_id, cJSON* payload) {
  for (int i = 2; i < MAX_PLAYER; i++) {
    if (player[i].in_table && i != exclude_id) {
      cJSON* copy = (payload != NULL) ? cJSON_Duplicate(payload, 1) : NULL;
      if (payload != NULL && copy == NULL) continue;
      send_json(player[i].sockfd, msg_id, copy);
    }
  }
}

/* 向牌桌伺服器請求摸牌或由牌山取一張牌 */
int request_card() {
  if (in_join) {
    send_json(table_sockfd, MSG_REQUEST_CARD, NULL);
    return 0;
  } else {
    return mj[card_point++];
  }
}

/* 更換指定位置的手牌並更新畫面 */
void change_card(int position, int card) {
  int i = (16 - pool[my_sit].num + position) * 2;
  if (position == pool[my_sit].num) i++;
  pool[my_sit].card[position] = (char)card;
  show_card(20, INDEX_X + i, INDEX_Y + 1, 1);
  wrefresh(stdscr);
  show_card(card, INDEX_X + i, INDEX_Y + 1, 1);
  wrefresh(stdscr);
}

/* 顯示摸到的新牌並紀錄思考時間與對局軌跡 */
void get_card(int card) {
  pool[my_sit].card[pool[my_sit].num] = (char)card;
  show_card(20, INDEX_X + 16 * 2 + 1, INDEX_Y + 1, 1);
  wrefresh(stdscr);
  show_card(card, INDEX_X + 16 * 2 + 1, INDEX_Y + 1, 1);
  wrefresh(stdscr);

  send_game_log("Draw", card, NULL);

  pool[my_sit].time += thinktime();
  display_time(my_sit);

  getting_card = 1;
}

void process_new_card(int sit, int card) {
  current_card = card;
  show_cardmsg(sit, 0);
  pool[sit].card[pool[sit].num] = (char)card;
  get_card(card);
  return_cursor();
  if (!check_flower(sit, card)) play_mode = THROW_CARD;
}

/* 記錄各座位打出的牌（牌河歷史），供 AI 狀態序列化使用 */
void record_discard(int sit, int card) {
  if (sit < 1 || sit > 4) return;
  if (card <= 0 || card == 20) return;
  if (pool[sit].discard_count < 0 ||
      pool[sit].discard_count >= POOL_MAX_DISCARDS) {
    return;
  }
  pool[sit].discards[pool[sit].discard_count++] = (char)card;
}

/* 將打出的牌繪製到牌河區域（card==20 代表撤銷上一張牌） */
void throw_card(int card) {
  int x, y;
  if (card == 20) {
    card_count--;
  }
  table_card[card_count / 17][card_count % 17] = (char)card;
  x = THROW_X + (card_count % 17) * 2;
  y = THROW_Y + card_count / 17 * 2;
  if (y % 4 == 3) {
    if (!color) attron(A_BOLD);
    show_card(card, x, y, 1);
    if (!color) attroff(A_BOLD);
  } else {
    show_card(card, x, y, 1);
  }
  if (card != 20) {
    card_count++;
  }
}

void send_one_card(int id) {
  if (id < 0 || id >= MAX_PLAYER) return;
  int sit = player[id].sit;
  if (sit < 1 || sit > 4) return;

  char card = mj[card_point++];
  current_card = card;
  pool[sit].card[pool[sit].num] = card;
  show_num(2, 70, 144 - card_point - 16, 2);

  /* 通知其餘玩家顯示該家摸牌牌背 (314 MSG_SHOW_NEW_CARD) */
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "sit", sit);
  cJSON_AddNumberToObject(payload, "mode", 2);
  broadcast_table_json(id, MSG_SHOW_NEW_CARD, payload);
  cJSON_Delete(payload);

  show_newcard(sit, 2);
  return_cursor();

  /* 廣播最新牌山指標 (306 MSG_CARD_POINT) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "count", card_point);
  broadcast_table_json(1, MSG_CARD_POINT, payload);
  cJSON_Delete(payload);

  show_cardmsg(sit, 0);
  card_owner = sit;

  /* 廣播目前持牌者座位 (305 MSG_CARD_OWNER) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "sit", sit);
  broadcast_table_json(1, MSG_CARD_OWNER, payload);
  cJSON_Delete(payload);

  /* 先傳送 304 MSG_GET_CARD，確保客戶端進入自摸/暗槓檢查前已更新手牌與 current_card */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "card", card);
  send_json(player[id].sockfd, MSG_GET_CARD, payload);

  clear_check_flag(sit);
  check_flag[sit][3] = check_kang(sit, card);
  check_flag[sit][4] = check_make(sit, card, 0);
  in_check[sit] = 0;
  for (int i = 1; i < check_number; i++) {
    if (check_flag[sit][i]) {
      getting_card = 1;
      in_check[sit] = 1;
      check_on = 1;

      /* 通知該玩家可暗槓或自摸 (501 MSG_CHECK_CARD) */
      payload = cJSON_CreateObject();
      cJSON_AddNumberToObject(payload, "eat", check_flag[sit][1]);
      cJSON_AddNumberToObject(payload, "pong", check_flag[sit][2]);
      cJSON_AddNumberToObject(payload, "kang", check_flag[sit][3]);
      cJSON_AddNumberToObject(payload, "win", check_flag[sit][4]);
      send_json(player[table[sit]].sockfd, MSG_CHECK_CARD, payload);
      break;
    }
  }

  gettimeofday(&before, NULL);
}

void next_player() {
  turn = next_turn(turn);

  /* 廣播輪到出牌的座位指標 (310 MSG_PLAYER_POINTER) */
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "sit", turn);
  broadcast_table_json(1, MSG_PLAYER_POINTER, payload);
  cJSON_Delete(payload);

  display_point(turn);
  return_cursor();
  if (table[turn] != 1) {
    /* 通知下一家可以摸牌 (303 MSG_CAN_GET) */
    send_json(player[table[turn]].sockfd, MSG_CAN_GET, NULL);

    show_newcard(turn, 1);
    return_cursor();
  } else {
    attron(A_REVERSE);
    show_card(10, INDEX_X + 16 * 2 + 1, INDEX_Y + 1, 1);
    attroff(A_REVERSE);
    wrefresh(stdscr);
    return_cursor();
    play_mode = GET_CARD;
    beep1();
  }

  /* 通知其餘玩家顯示下一家待摸牌提示 (314 MSG_SHOW_NEW_CARD) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "sit", turn);
  cJSON_AddNumberToObject(payload, "mode", 1);
  broadcast_table_json(table[turn], MSG_SHOW_NEW_CARD, payload);
  cJSON_Delete(payload);
}

int next_turn(int current_turn) {
  current_turn++;
  if (current_turn == 5) current_turn = 1;
  if (!table[current_turn]) current_turn = next_turn(current_turn);
  return current_turn;
}

void display_pool(int sit) {
  char msg_buf[255];
  size_t offset = 0;

  msg_buf[0] = '\0';
  for (int i = 0; i < pool[sit].num && offset < sizeof(msg_buf) - 1; i++) {
    int written = snprintf(msg_buf + offset, sizeof(msg_buf) - offset, "%2d",
                           pool[sit].card[i]);
    if (written <= 0) break;
    if ((size_t)written >= sizeof(msg_buf) - offset) {
      offset = sizeof(msg_buf) - 1;
      break;
    }
    offset += (size_t)written;
  }
  display_comment(msg_buf);
}
void sort_pool(int sit) {
  int i, j, max;
  char tmp;

  max = pool[sit].num;
  for (i = 0; i < max; i++)
    for (j = 0; j < max - i - 1; j++)
      if (pool[sit].card[j] > pool[sit].card[j + 1]) {
        tmp = pool[sit].card[j];
        pool[sit].card[j] = pool[sit].card[j + 1];
        pool[sit].card[j + 1] = tmp;
      }
}

void sort_card(int mode) {
  int i, j, max;
  char tmp;

  if (mode)
    max = pool[my_sit].num + 1;
  else
    max = pool[my_sit].num;
  for (i = 0; i < max; i++)
    for (j = 0; j < max - i - 1; j++)
      if (pool[my_sit].card[j] > pool[my_sit].card[j + 1]) {
        tmp = pool[my_sit].card[j];
        pool[my_sit].card[j] = pool[my_sit].card[j + 1];
        pool[my_sit].card[j + 1] = tmp;
      }
  for (i = 0; i < pool[my_sit].num; i++) {
    show_card(20, INDEX_X + (16 - pool[my_sit].num + i) * 2, INDEX_Y + 1, 1);
    wrefresh(stdscr);
    show_card(pool[my_sit].card[i], INDEX_X + (16 - pool[my_sit].num + i) * 2,
              INDEX_Y + 1, 1);
    wrefresh(stdscr);
  }
  if (mode) {
    show_card(20, INDEX_X + (16 - pool[my_sit].num + i) * 2 + 1, INDEX_Y + 1,
              1);
    wrefresh(stdscr);
    show_card(pool[my_sit].card[pool[my_sit].num],
              INDEX_X + (16 - pool[my_sit].num + i) * 2 + 1, INDEX_Y + 1, 1);
    wrefresh(stdscr);
  }
  return_cursor();
}

void new_game() {
  clear_screen_area(0, 2, 18, 54);
  show_cardmsg(my_sit, 0);
  draw_table();
  wrefresh(stdscr);
}

void opening() {
  int i, j;

  new_game();
  input_mode = PLAY_MODE;
  for (i = 1; i <= 4; i++) {
    in_check[i] = 0;
    pool[i].first_round = 1;
    wait_hit[i] = 0;
    pool[i].num = 16;
    check_for[i] = 0;
    pool[i].out_card_index = 0;
    pool[i].discard_count = 0;
    memset(pool[i].discards, 0, sizeof(pool[i].discards));
    for (j = 0; j < 8; j++) pool[i].flower[j] = 0;
    pool[i].time = 0;
  }
  display_info();
  current_item = pool[my_sit].num;
  draw_index(pool[my_sit].num + 1);
  for (i = 0; i < 16; i++) pool[my_sit].card[i] = 0;
  pos_x = INDEX_X + current_item * 2 + 1;
  pos_y = INDEX_Y;
  play_mode = 0;
  getting_card = 0;
  card_count = 0;
  check_on = 0;
  for (i = 1; i <= 4; i++) {
    if (i != my_sit && table[i]) show_cardback(i);
  }
}

/* 隨機指派四家門風並廣播門風、出牌指標與持牌者資訊 */
static void assign_and_broadcast_winds(void) {
  turn = info.dealer;
  int start = generate_random(4);
  pool[start % 4 + 1].door_wind = 1;
  pool[(start + 1) % 4 + 1].door_wind = 2;
  pool[(start + 2) % 4 + 1].door_wind = 3;
  pool[(start + 3) % 4 + 1].door_wind = 4;

  /* 廣播四家門風資訊 (518 MSG_WIND_INFO) */
  cJSON* payload = cJSON_CreateObject();
  cJSON* winds = cJSON_CreateArray();
  for (int s = 1; s <= 4; s++) {
    cJSON_AddItemToArray(winds, cJSON_CreateNumber(pool[s].door_wind));
  }
  cJSON_AddItemToObject(payload, "winds", winds);
  broadcast_table_json(1, MSG_WIND_INFO, payload);
  cJSON_Delete(payload);

  wmvaddstr(stdscr, 2, 64, sit_name[(unsigned char)pool[my_sit].door_wind]);
  if (!table[turn]) turn = next_turn(turn);
  card_owner = turn;

  /* 廣播輪到出牌的座位指標 (310 MSG_PLAYER_POINTER) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "sit", turn);
  broadcast_table_json(1, MSG_PLAYER_POINTER, payload);
  cJSON_Delete(payload);

  /* 廣播目前持牌者座位 (305 MSG_CARD_OWNER) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "sit", card_owner);
  broadcast_table_json(1, MSG_CARD_OWNER, payload);
  cJSON_Delete(payload);

  display_point(turn);
}

/* 洗牌、發送四家各 16 張起手牌，並發給莊家第 17 張開門牌 */
static void deal_initial_hands(void) {
  card_point = 0;
  card_index = 143;

  generate_card();
  /* 依序發送 16 張起手牌給四家玩家 */
  for (int sit = 1; sit <= 4; sit++) {
    if (!table[sit]) continue;
    pool[sit].first_round = 1;

    cJSON* cards = cJSON_CreateArray();
    for (int i = 0; i < 16; i++) {
      char card = mj[card_point++];
      pool[sit].card[i] = card;
      cJSON_AddItemToArray(cards, cJSON_CreateNumber(card));
    }
    sort_pool(sit);

    if (table[sit] != 1) {
      /* 傳送起手牌給非桌長玩家 (302 MSG_DEAL_CARDS) */
      cJSON* payload = cJSON_CreateObject();
      cJSON_AddItemToObject(payload, "cards", cards);
      send_json(player[table[sit]].sockfd, MSG_DEAL_CARDS, payload);
    } else {
      cJSON_Delete(cards);
      sort_card(0);
    }
  }

  /* 發給莊家第 17 張開門牌 */
  char dealer_card = mj[card_point++];
  current_card = dealer_card;

  /* 通知莊家取得開門牌 (304 MSG_GET_CARD) */
  if (table[turn] != 1) {
    show_newcard(turn, 2);
    return_cursor();

    cJSON* payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "card", dealer_card);
    send_json(player[table[turn]].sockfd, MSG_GET_CARD, payload);

    pool[turn].card[pool[turn].num] = dealer_card;
  } else {
    pool[1].card[pool[1].num] = dealer_card;
    show_card(pool[1].card[pool[my_sit].num], INDEX_X + 16 * 2 + 1, pos_y + 1,
              1);
    wrefresh(stdscr);
    return_cursor();
    play_mode = THROW_CARD;
  }

  /* 通知其餘玩家顯示莊家摸牌牌背 (314 MSG_SHOW_NEW_CARD) */
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "sit", turn);
  cJSON_AddNumberToObject(payload, "mode", 2);
  broadcast_table_json(table[turn], MSG_SHOW_NEW_CARD, payload);
  cJSON_Delete(payload);
}

/* 處理開局四家手牌補花並廣播剩餘牌山計數 */
static void resolve_opening_flowers(void) {
  in_play = 1;
  /* 由莊家開始依序補花 */
  int sit = turn;
  while (check_begin_flower(sit, pool[sit].card[16], 16)) {
  }
  for (int i = 0; i < 4; i++) {
    for (int j = 0; j < 16; j++) {
      if (table[sit]) {
        while (check_begin_flower(sit, pool[sit].card[j], j)) {
        }
      }
    }
    sort_pool(sit);
    sit = next_turn(sit);
  }
  current_card = pool[turn].card[16];
  show_num(2, 70, 144 - card_point - 16, 2);
  return_cursor();

  /* 廣播最新牌山指標 (306 MSG_CARD_POINT) */
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "count", card_point);
  broadcast_table_json(1, MSG_CARD_POINT, payload);
  cJSON_Delete(payload);
}

/* 檢查莊家起手是否可暗槓或天胡，並通知全桌整理手牌 */
static void check_opening_dealer_actions(void) {
  clear_check_flag(turn);
  check_flag[turn][3] = check_kang(turn, current_card);
  check_flag[turn][4] = check_make(turn, current_card, 0);
  in_check[turn] = 0;
  for (int i = 1; i < check_number; i++) {
    if (check_flag[turn][i]) {
      getting_card = 1;
      in_check[turn] = 1;
      check_on = 1;
      if (turn == my_sit) {
        init_check_mode();
      } else if (table[turn] > 0 && table[turn] < MAX_PLAYER) {
        /* 501 MSG_CHECK_CARD：通知非桌長莊家可暗槓或天胡 */
        cJSON* payload = cJSON_CreateObject();
        cJSON_AddNumberToObject(payload, "eat", 0);
        cJSON_AddNumberToObject(payload, "pong", 0);
        cJSON_AddNumberToObject(payload, "kang", check_flag[turn][3]);
        cJSON_AddNumberToObject(payload, "win", check_flag[turn][4]);
        send_json(player[table[turn]].sockfd, MSG_CHECK_CARD, payload);
      }
      break;
    }
  }

  /* 通知非莊家玩家整理手牌 (308 MSG_SORT_CARD, mode=0) */
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "mode", 0);
  broadcast_table_json(table[turn], MSG_SORT_CARD, payload);
  cJSON_Delete(payload);

  if (turn != my_sit) {
    /* 通知非桌長莊家整理 17 張手牌 (308 MSG_SORT_CARD, mode=1) */
    payload = cJSON_CreateObject();
    cJSON_AddNumberToObject(payload, "mode", 1);
    send_json(player[table[turn]].sockfd, MSG_SORT_CARD, payload);
  }

  if (turn == my_sit) {
    sort_card(1);
  } else {
    sort_card(0);
  }
  gettimeofday(&before, NULL);
}

void open_deal() {
  assign_and_broadcast_winds();
  deal_initial_hands();
  resolve_opening_flowers();
  check_opening_dealer_actions();
}

void err(char* errmsg) { display_comment(errmsg); }

void init_variable() {
  int i;

  my_name[0] = 0;
  my_pass[0] = 0;
  pass_login = 0;
  set_beep = 1;
  in_play = 0;
  in_serv = 0;
  in_join = 0;
  in_kang = 0;
  new_client = 0;
  player_num = 0;
  check_x = org_check_x;
  check_y = org_check_y;
  check_number = 5;
  input_mode = ASK_MODE;
  info.wind = 1;
  info.dealer = 1;
  info.cont_dealer = 0;
  info.base_value = DEFAULT_BASE;
  info.tai_value = DEFAULT_TAI;
  for (i = 0; i < 5; i++) {
    table[i] = 0;
  }
  player[0].money = 0;
  on_seat = 0;
  check_on = 0;
  send_card_on = 0;
  send_card_request = 0;
  next_player_on = 0;
  global_win = newwin(1, 63, org_talk_y, 11);
  playing_win = newwin(1, 43, org_talk_y, 11);
  ask.question = 1;
  h_head = 0;
  h_tail = h_point = 1;
  keypad(stdscr, TRUE);
  meta(stdscr, TRUE);
}

void clear_variable() {
  int i;

  for (i = 2; i < MAX_PLAYER; i++) {
    if (player[i].in_table) player[i].in_table = 0;
  }
  for (i = 1; i <= 4; i++) table[i] = 0;
  player_in_table = 0;
}

/* 動態計算 select() 所需的最大檔案描述子加一 */
static int calculate_max_fd(void) {
  int max_nfds = gps_sockfd + 1;
  if (table_sockfd >= max_nfds) max_nfds = table_sockfd + 1;
  if (serv_sockfd >= max_nfds) max_nfds = serv_sockfd + 1;
  if (in_serv) {
    for (int i = 2; i < MAX_PLAYER; i++) {
      if (player[i].in_table && player[i].sockfd >= max_nfds) {
        max_nfds = player[i].sockfd + 1;
      }
    }
  }
  return max_nfds;
}

/* 觸發 AI 自動摸牌與出牌（吃/碰/槓/胡與自摸判斷已統一由 checkscr.c:init_check_mode 處理） */
static void run_ai_turn_hooks(void) {
  if (!ai_is_enabled() || input_mode != PLAY_MODE) return;

  /* AI 自動摸牌觸發點 */
  if (play_mode == GET_CARD) {
    action_draw_card();
  }

  /* AI 自動出牌觸發點 */
  if (input_mode == PLAY_MODE && play_mode == THROW_CARD && ai_is_enabled()) {
    ai_decision_t dec = ai_get_decision(AI_PHASE_DISCARD, current_card, 0);
    if (dec.action == AI_ACTION_DISCARD) {
      int idx = -1;
      /* 搜尋目前手牌 (0 .. num - 1) */
      for (int i = 0; i < pool[my_sit].num; i++) {
        if (pool[my_sit].card[i] == dec.card) {
          idx = i;
          break;
        }
      }
      /* 若不在既有手牌中，檢查剛摸入的新牌（索引為 pool[my_sit].num） */
      if (idx == -1 && pool[my_sit].card[pool[my_sit].num] == dec.card) {
        idx = pool[my_sit].num;
      }

      if (idx != -1) {
        current_item = idx;
        action_throw_card(idx);
      } else {
        /* 防止 AI 回傳非法牌導致 0.1 秒無窮重試迴圈 */
        display_comment("AI 回傳手牌中不存在的牌，已自動切換為手動模式。");
        ai_set_enabled(0);
      }
    } else if (ai_is_enabled()) {
      /* 出牌階段收到非出牌動作時關閉 AI，避免重複呼叫 API */
      display_comment("AI 回傳無效的出牌動作，已自動切換為手動模式。");
      ai_set_enabled(0);
    }
  }
}

/* 偵測桌長端對局是否超過 10 秒無進展並輸出診斷日誌 */
static void check_host_deadlock(void) {
  static time_t last_progress = 0;
  static int last_serial = -1;
  if (last_serial != move_serial) {
    last_serial = move_serial;
    last_progress = time(NULL);
    return;
  }
  if (time(NULL) - last_progress <= 10) return;

  /* 僅於對局或狀態轉換期間停滯時寫入診斷紀錄 */
  if (in_play || check_on || next_player_request || send_card_request) {
    cJSON* diag = cJSON_CreateObject();
    cJSON_AddStringToObject(diag, "error", "Potential Deadlock Detected");
    cJSON_AddBoolToObject(diag, "in_play", in_play);
    cJSON_AddBoolToObject(diag, "check_on", check_on);
    cJSON_AddBoolToObject(diag, "next_player_request", next_player_request);
    cJSON_AddBoolToObject(diag, "next_player_on", next_player_on);
    cJSON_AddBoolToObject(diag, "send_card_request", send_card_request);
    cJSON_AddBoolToObject(diag, "send_card_on", send_card_on);
    cJSON_AddNumberToObject(diag, "move_serial", move_serial);
    cJSON_AddNumberToObject(diag, "turn", turn);
    cJSON_AddNumberToObject(diag, "play_mode", play_mode);
    cJSON_AddNumberToObject(diag, "input_mode", input_mode);

    cJSON* in_chk_arr = cJSON_CreateArray();
    for (int k = 1; k <= 4; k++) {
      cJSON_AddItemToArray(in_chk_arr, cJSON_CreateNumber(in_check[k]));
    }
    cJSON_AddItemToObject(diag, "in_check_states", in_chk_arr);

    send_game_log("DEADLOCK_DIAG", 0, diag);
    cJSON_Delete(diag);
    last_progress = time(NULL); /* 每 10 秒至多紀錄一次 */
  }
}

/* 處理海底流局結算、廣播通知並開始下一局 */
static void handle_sea_bottom_draw(void) {
  for (int i = 1; i <= 4; i++) {
    if (table[i] && i != my_sit) {
      show_allcard(i);
      show_kang(i);
    }
  }
  info.cont_dealer++;
  send_pool_card();
  /* 廣播海底流局 (330 MSG_SEA_BOTTOM) */
  broadcast_table_json(1, MSG_SEA_BOTTOM, NULL);
  broadcast_game_result(0, 0, NULL, NULL);
  clear_screen_area(THROW_Y, THROW_X, 8, 34);
  wmvaddstr(stdscr, THROW_Y + 3, THROW_X + 12, "海 底 流 局");
  return_cursor();
  wait_a_key(PRESS_ANY_KEY_TO_CONTINUE);
  /* 廣播新局開始 (290 MSG_NEW_ROUND) */
  broadcast_table_json(1, MSG_NEW_ROUND, NULL);
  opening();
  open_deal();
}

/* 處理桌長端（伺服器模式）的新連線、玩家封包、等待開局與回合推進事件 */
static void process_host_events(void) {
  check_host_deadlock();

  /* 檢查新進玩家連線 */
  if (serv_sockfd >= 0 && FD_ISSET(serv_sockfd, &rfds)) {
    if (new_client) {
      accept_new_client();
    }
  }

  /* 讀取各連線玩家傳來的封包 */
  for (int i = 2; i < MAX_PLAYER; i++) {
    if (player[i].in_table && player[i].sockfd >= 0 &&
        FD_ISSET(player[i].sockfd, &rfds)) {
      int msg_id_val = 0;
      cJSON* data = NULL;
      if (!recv_json(player[i].sockfd, &msg_id_val, &data)) {
        close_client(i);
        if (data) cJSON_Delete(data);
      } else {
        process_msg(i, msg_id_val, data, FROM_CLIENT);
        if (data) cJSON_Delete(data);
      }
    }
  }

  /* 等待所有玩家按鍵確認進入下一局 */
  if (waiting) {
    bool all_ready = true;
    for (int i = 1; i <= 4; i++) {
      if (table[i] && !wait_hit[i]) {
        all_ready = false;
        break;
      }
    }
    if (all_ready) {
      waiting = 0;
      /* 廣播新局開始 (290 MSG_NEW_ROUND) */
      broadcast_table_json(1, MSG_NEW_ROUND, NULL);
      opening();
      open_deal();
    }
  }

  /* 檢查是否仍有玩家處於吃/碰/槓/胡回應階段 */
  if (check_on) {
    bool any_in_check = false;
    for (int i = 1; i <= 4; i++) {
      if (table[i] && in_check[i]) {
        any_in_check = true;
        break;
      }
    }
    if (!any_in_check) {
      check_on = 0;
      next_player_on = 1;
      send_card_on = 1;
      compare_check();
    }
  }

  if (next_player_request && next_player_on) {
    if (144 - card_point <= 16) {
      handle_sea_bottom_draw();
    } else {
      next_player();
      next_player_request = 0;
    }
  }

  if (send_card_request && send_card_on) {
    send_one_card(table[turn]);
    send_card_request = 0;
  }
}

/* 偵測入桌端是否超過 15 秒停滯於出牌或檢查階段 */
static void check_client_stall(void) {
  static time_t last_join_progress = 0;
  static int last_join_serial = -1;
  if (last_join_serial != move_serial) {
    last_join_serial = move_serial;
    last_join_progress = time(NULL);
    return;
  }
  if (time(NULL) - last_join_progress <= 15) return;

  if (play_mode != WAIT_CARD || input_mode == CHECK_MODE) {
    cJSON* diag = cJSON_CreateObject();
    cJSON_AddStringToObject(diag, "error", "Client Stall Detected");
    cJSON_AddNumberToObject(diag, "play_mode", play_mode);
    cJSON_AddNumberToObject(diag, "input_mode", input_mode);
    cJSON_AddNumberToObject(diag, "move_serial", move_serial);
    send_game_log("CLIENT_STALL_DIAG", 0, diag);
    cJSON_Delete(diag);
    last_join_progress = time(NULL);
  }
}

/* 處理入桌端（客戶端模式）的停滯偵測與牌桌伺服器封包讀取 */
static void process_join_events(void) {
  check_client_stall();

  if (table_sockfd >= 0 && FD_ISSET(table_sockfd, &rfds)) {
    int msg_id_val = 0;
    cJSON* data = NULL;
    if (!recv_json(table_sockfd, &msg_id_val, &data)) {
      if (table_sockfd < FD_SETSIZE) {
        FD_CLR(table_sockfd, &afds);
      }
      close(table_sockfd);
      table_sockfd = -1;
      in_join = 0;
      input_mode = TALK_MODE;
      init_global_screen();
      if (data) cJSON_Delete(data);
    } else {
      process_msg(1, msg_id_val, data, FROM_SERV);
      if (data) cJSON_Delete(data);
    }
  }
}

/*
 * 客戶端主迴圈 (Main Loop)
 * 處理連線、輸入、AI 決策與遊戲流程控制。
 */
void gps() {
  char msg_buf[255];
  char ans_buf[255];

  init_global_screen();
  input_mode = 0;
  snprintf(msg_buf, sizeof(msg_buf), "連往 QKMJ Server %s %d", GPS_IP,
           GPS_PORT);
  display_comment(msg_buf);
  if (init_socket(GPS_IP, GPS_PORT, &gps_sockfd) < 0) {
    endwin();
    fprintf(stderr, "無法連往 QKMJ Server %s:%d\n", GPS_IP, GPS_PORT);
    exit(1);
  }
  snprintf(msg_buf, sizeof(msg_buf),
           "歡迎來到 QKMJ 休閒麻將 Ver %c.%2s AI (Build: %s)", QKMJ_VERSION[0],
           QKMJ_VERSION + 1, GIT_HASH);
  display_comment(msg_buf);
  display_comment("原作者 sywu (吳先祐 Shian-Yow Wu) ");
  display_comment("Forked Source: https://github.com/edwardchuang/qkmj");
  display_local_ips();
  get_my_info();

  /* 傳送版本與建置資訊 (100 MSG_CHECK_VERSION) */
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "version", QKMJ_VERSION);
  cJSON_AddStringToObject(payload, "build", GIT_HASH);
  send_json(gps_sockfd, MSG_CHECK_VERSION, payload);

  /* 傳送作業系統帳號名稱 (99 MSG_GET_USERNAME) */
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "username", my_username);
  send_json(gps_sockfd, MSG_GET_USERNAME, payload);

  pass_count = 0;
  strncpy(ans_buf, (char*)my_name, sizeof(ans_buf) - 1);
  ans_buf[sizeof(ans_buf) - 1] = '\0';
  if (my_name[0] == 0 || my_pass[0] == 0) {
    do {
      ask_question("請輸入你的名字：", ans_buf, 10, 1);
    } while (ans_buf[0] == 0);
    ans_buf[10] = '\0';
  }

  /* 傳送登入名稱 (101 MSG_LOGIN) */
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "name", ans_buf);
  send_json(gps_sockfd, MSG_LOGIN, payload);

  strncpy((char*)my_name, ans_buf, sizeof(my_name) - 1);
  my_name[sizeof(my_name) - 1] = '\0';

  FD_ZERO(&afds);
  FD_SET(gps_sockfd, &afds);
  FD_SET(0, &afds);

  for (;;) {
    memmove((char*)&rfds, (char*)&afds, sizeof(rfds));
    nfds = calculate_max_fd();

    struct timeval select_tv;
    if (ai_is_enabled()) {
      select_tv.tv_sec = 0;
      select_tv.tv_usec = 100000; /* AI 模式每 0.1 秒輪詢一次 */
    } else {
      select_tv.tv_sec = 1;
      select_tv.tv_usec = 0; /* 一般模式每 1 秒逾時一次 */
    }

    if (select(nfds, &rfds, NULL, NULL, &select_tv) < 0) {
      if (errno != EINTR) {
        endwin();
        fprintf(stderr, "Select Error: %s\n", strerror(errno));
        exit(1);
      }
      continue;
    }

    if (FD_ISSET(0, &rfds) && input_mode) {
      process_key();
    }

    run_ai_turn_hooks();

    /* 檢查來自 GPS 伺服器的封包 */
    if (FD_ISSET(gps_sockfd, &rfds)) {
      int msg_id_val = 0;
      cJSON* data = NULL;
      if (!recv_json(gps_sockfd, &msg_id_val, &data)) {
        shutdown(gps_sockfd, 2);
        if (in_join) close_join();
        if (in_serv) close_serv();
        endwin();
        fprintf(stderr, "Closed by QKMJ Server.\n");
        exit(0);
      } else {
        process_msg(0, msg_id_val, data, FROM_GPS);
        if (data) cJSON_Delete(data);
      }
    }

    if (in_serv) {
      process_host_events();
    }
    if (in_join) {
      process_join_events();
    }
  }
}

void read_qkmjrc() {
  FILE* qkmjrc_fp;
  char msg_buf[256];
  char msg_buf1[256];
  char event[80];
  char* str1;
  char rc_name[255];
  const char* env_path = getenv("QKMJRC_PATH");

  if (env_path != NULL && env_path[0] != '\0') {
    strncpy(rc_name, env_path, sizeof(rc_name) - 1);
    rc_name[sizeof(rc_name) - 1] = '\0';
  } else {
    const char* home = getenv("HOME");
    if (home == NULL || home[0] == '\0') {
      return;
    }
    snprintf(rc_name, sizeof(rc_name), "%s/%s", home, QKMJRC);
  }

  printf("Loading configuration from: %s\n", rc_name);

  if ((qkmjrc_fp = fopen(rc_name, "r")) != NULL) {
    while (fgets(msg_buf, 80, qkmjrc_fp) != NULL) {
      Tokenize(msg_buf);
      if (narg == 0) continue;
      my_strupr(event, (char*)cmd_argv[1]);
      if (strncmp(event, "LOGIN", sizeof(event)) == 0) {
        if (narg > 1) {
          cmd_argv[2][10] = 0;
          strncpy((char*)my_name, (char*)cmd_argv[2], sizeof(my_name) - 1);
          my_name[sizeof(my_name) - 1] = '\0';
        }
      } else if (strncmp(event, "PASSWORD", sizeof(event)) == 0) {
        if (narg > 1) {
          cmd_argv[2][8] = 0;
          strncpy((char*)my_pass, (char*)cmd_argv[2], sizeof(my_pass) - 1);
          my_pass[sizeof(my_pass) - 1] = '\0';
        }
      } else if (strncmp(event, "SERVER", sizeof(event)) == 0) {
        if (narg > 1) {
          strncpy(GPS_IP, (char*)cmd_argv[2], sizeof(GPS_IP) - 1);
          GPS_IP[sizeof(GPS_IP) - 1] = '\0';
        }
        if (narg > 2) {
          GPS_PORT = atoi((char*)cmd_argv[3]);
        }
      } else if (strncmp(event, "NOTE", sizeof(event)) == 0) {
        if (narg > 1) {
          str1 = strtok(msg_buf, " \n\t\r");
          if (str1 != NULL) {
            str1 = strtok(NULL, "\n\t\r");
          }
          if (str1 != NULL) {
            strncpy((char*)my_note, str1, sizeof(my_note) - 1);
            my_note[sizeof(my_note) - 1] = '\0';
          }
        }
      } else if (strncmp(event, "BASE_VALUE", sizeof(event)) == 0) {
        if (narg > 1) {
          info.base_value = atoi((char*)cmd_argv[2]);
        }
      } else if (strncmp(event, "TAI_VALUE", sizeof(event)) == 0) {
        if (narg > 1) {
          info.tai_value = atoi((char*)cmd_argv[2]);
        }
      } else if (strncmp(event, "BEEP", sizeof(event)) == 0) {
        if (narg > 1) {
          my_strupr(msg_buf1, (char*)cmd_argv[2]);
          if (strncmp(msg_buf1, "OFF", sizeof(msg_buf1)) == 0) {
            set_beep = 0;
          }
        }
      }
    }
    fclose(qkmjrc_fp);
  }
}

static void handle_exit_signal(int sig) {
  (void)sig;
  leave();
}

int main(int argc, char** argv) {
#ifdef DEBUG
  printf("Ready for debugger. PID: %d\n", getpid());
  printf("Press 'g' and Enter to start the game...\n");
  while (getchar() != 'g');
#endif

  setlocale(LC_ALL, "");
  setenv("TERM", "xterm", 1);

  /* init curses */
  initscr();
  start_color();
  init_pair(1, COLOR_WHITE, COLOR_BLACK);
  /* init curses end */
  cbreak();
  noecho();
  nonl();
  clear();
#ifdef SIGIOT
  signal(SIGINT, handle_exit_signal);
  signal(SIGIOT, handle_exit_signal);
  signal(SIGPIPE, handle_exit_signal);
#endif
  init_variable();
  strncpy(GPS_IP, DEFAULT_GPS_IP, sizeof(GPS_IP) - 1);
  GPS_IP[sizeof(GPS_IP) - 1] = '\0';
  GPS_PORT = DEFAULT_GPS_PORT;
  read_qkmjrc();
  ai_init();
  if (argc >= 3) {
    strncpy(GPS_IP, argv[1], sizeof(GPS_IP) - 1);
    GPS_IP[sizeof(GPS_IP) - 1] = '\0';
    GPS_PORT = atoi(argv[2]);
  } else if (argc == 2) {
    strncpy(GPS_IP, argv[1], sizeof(GPS_IP) - 1);
    GPS_IP[sizeof(GPS_IP) - 1] = '\0';
    GPS_PORT = DEFAULT_GPS_PORT;
  }
  gps();
  ai_cleanup();
  exit(0);
}
