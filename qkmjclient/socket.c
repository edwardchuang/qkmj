#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "mjdef.h"

#include "protocol.h"
#include "protocol_def.h"
#include "qkmj.h"

struct passwd* userdata;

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

/*
 * 檢查指定的檔案描述子是否有可讀取的資料。
 * 有資料回傳 1，無資料回傳 0，發生錯誤或無效描述子回傳 -1。
 */
int Check_for_data(int fd) {
  if (fd < 0 || fd >= FD_SETSIZE) return -1;

  fd_set wait_set;
  struct timeval tm;

  FD_ZERO(&wait_set);
  FD_SET(fd, &wait_set);

  tm.tv_sec = 0;
  tm.tv_usec = 500;
  return select(fd + 1, &wait_set, NULL, NULL, &tm);
}

void init_serv_socket() {
  struct sockaddr_in serv_addr;
  const int max_attempts = 1000;
  int bound = 0;

  /* 開啟 TCP 監聽 Socket */
  if ((serv_sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
    err("Server: cannot open stream socket");
    return;
  }

  int optval = 1;
  setsockopt(serv_sockfd, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));

  /* 綁定本機位址，限制重試次數避免連接埠耗盡時無窮迴圈 */
  memset((char*)&serv_addr, 0, sizeof(serv_addr));
  serv_addr.sin_family = AF_INET;
  serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);
  for (int attempt = 0; attempt < max_attempts; attempt++) {
    if (SERV_PORT > 65535) {
      SERV_PORT = DEFAULT_SERV_PORT;
    }
    serv_addr.sin_port = htons((uint16_t)SERV_PORT);
    SERV_PORT++;
    if (bind(serv_sockfd, (struct sockaddr*)&serv_addr, sizeof(serv_addr)) ==
        0) {
      bound = 1;
      break;
    }
  }
  if (!bound) {
    err("Server: cannot bind local address");
    close(serv_sockfd);
    serv_sockfd = -1;
    return;
  }
  if (listen(serv_sockfd, 10) < 0) {
    err("Server: listen failed");
    close(serv_sockfd);
    serv_sockfd = -1;
    return;
  }
  if (serv_sockfd < FD_SETSIZE) {
    FD_SET(serv_sockfd, &afds);
  }
}

void get_my_info() {
  userdata = getpwuid(getuid());
  const char* username =
      (userdata != NULL && userdata->pw_name != NULL) ? userdata->pw_name
                                                      : "unknown";
  strncpy(my_username, username, sizeof(my_username) - 1);
  my_username[sizeof(my_username) - 1] = '\0';
}

int init_socket(char* host, int portnum, int* sockfd) {
  struct sockaddr_in serv_addr;
  struct hostent* hp;

  *sockfd = -1;
  memset((char*)&serv_addr, 0, sizeof(serv_addr));
  serv_addr.sin_family = AF_INET;

  if ((hp = gethostbyname(host)) == NULL || hp->h_addrtype != AF_INET) {
    serv_addr.sin_addr.s_addr = inet_addr(host);
  } else {
    memmove(&serv_addr.sin_addr, hp->h_addr_list[0], (size_t)hp->h_length);
  }

  serv_addr.sin_port = htons((uint16_t)portnum);

  /* 開啟 TCP Socket */
  if ((*sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
    err("client: cannot open stream socket");
    return -1;
  }

  /* 連線至伺服器，失敗時關閉 Socket 避免檔案描述符洩漏 */
  if (connect(*sockfd, (struct sockaddr*)&serv_addr, sizeof(serv_addr)) < 0) {
    close(*sockfd);
    *sockfd = -1;
    return -1;
  }
  return 0;
}

void accept_new_client() {
  socklen_t alen;
  int player_id;
  char msg_buf[255];
  cJSON* payload;

  /* 尋找空位 */
  int i = 2;
  for (; i < MAX_PLAYER; i++) {
    if (!player[i].in_table) break;
  }
  if (i == MAX_PLAYER) {
    /* 桌內已達上限，接受後立刻關閉連線避免 select 持續觸發 */
    struct sockaddr_in tmp_addr;
    socklen_t tmp_len = sizeof(tmp_addr);
    int tmp_fd = accept(serv_sockfd, (struct sockaddr*)&tmp_addr, &tmp_len);
    if (tmp_fd >= 0) close(tmp_fd);
    err("Too many players!");
    new_client = 0;
    return;
  }
  player_id = i;
  alen = sizeof(player[player_id].addr);
  int client_fd =
      accept(serv_sockfd, (struct sockaddr*)&player[player_id].addr, &alen);
  if (client_fd < 0) {
    err("Server: accept failed");
    return;
  }
  if (client_fd >= FD_SETSIZE) {
    close(client_fd);
    err("Server: socket fd exceeds FD_SETSIZE");
    return;
  }
  player[player_id].sockfd = client_fd;
  FD_SET(player[player_id].sockfd, &afds);
  player[player_id].in_table = 1;
  player[player_id].sit = 0;
  player[player_id].is_ai = 0;
  player_in_table++;
  /* 為新進玩家指派空座位 */
  if (player_in_table <= PLAYER_NUM) {
    for (int j = 1; j <= 4; j++) {
      if (!table[j]) {
        player[player_id].sit = j;
        table[j] = player_id;
        break;
      }
    }
  }
  snprintf(msg_buf, sizeof(msg_buf), "%s 加入此桌，目前人數 %d ",
           new_client_name, player_in_table);
  send_gps_line(msg_buf);
  snprintf(player[player_id].name, sizeof(player[player_id].name), "%s",
           new_client_name);
  player[player_id].id = new_client_id;
  player[player_id].money = new_client_money;

  /* 廣播新進玩家資訊給所有入桌玩家（含新玩家本人，201 MSG_NEW_COMER_INFO） */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "user_id", player_id);
  cJSON_AddNumberToObject(payload, "sit", player[player_id].sit);
  cJSON_AddNumberToObject(payload, "count", player_in_table);
  cJSON_AddStringToObject(payload, "name", player[player_id].name);
  broadcast_table_json(1, MSG_NEW_COMER_INFO, payload);
  cJSON_Delete(payload);

  /* 單獨傳送身分與座位資訊給新進玩家 (205 MSG_MY_INFO) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "user_id", player_id);
  cJSON_AddNumberToObject(payload, "sit", player[player_id].sit);
  cJSON_AddStringToObject(payload, "name", player[player_id].name);
  send_json(player[player_id].sockfd, MSG_MY_INFO, payload);

  /* 廣播新進玩家金額資訊給所有入桌玩家 (202 MSG_UPDATE_MONEY_P2P) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "user_id", player_id);
  cJSON_AddNumberToObject(payload, "money", new_client_money);
  cJSON_AddNumberToObject(payload, "db_id", new_client_id);
  broadcast_table_json(1, MSG_UPDATE_MONEY_P2P, payload);
  cJSON_Delete(payload);

  new_client = 0;

  /* 將目前已在桌內的其他玩家資訊逐一同步給新進玩家 */
  for (int j = 1; j < MAX_PLAYER; j++) {
    if (player[j].in_table && j != player_id) {
      /* 傳送既有玩家基本資料 (203 MSG_OTHER_INFO) */
      payload = cJSON_CreateObject();
      cJSON_AddNumberToObject(payload, "user_id", j);
      cJSON_AddNumberToObject(payload, "sit", player[j].sit);
      cJSON_AddStringToObject(payload, "name", player[j].name);
      send_json(player[player_id].sockfd, MSG_OTHER_INFO, payload);

      /* 傳送既有玩家金額資訊 (202 MSG_UPDATE_MONEY_P2P) */
      payload = cJSON_CreateObject();
      cJSON_AddNumberToObject(payload, "user_id", j);
      cJSON_AddNumberToObject(payload, "money", player[j].money);
      cJSON_AddNumberToObject(payload, "db_id", player[j].id);
      send_json(player[player_id].sockfd, MSG_UPDATE_MONEY_P2P, payload);
    }
  }
  /* 若桌內人數已達開局人數，向 GPS 請求本局 match_id 後正式開局 */
  if (player_in_table == PLAYER_NUM) {
    send_json(gps_sockfd, MSG_GAME_START_REQ, NULL);
  }
}

void close_client(int player_id) {
  char msg_buf[255];
  cJSON* payload;

  if (player_id < 0 || player_id >= MAX_PLAYER) return;

  if (player_in_table == 4) {
    init_global_screen();
    input_mode = TALK_MODE;
  }
  if (player_in_table > 0) {
    player_in_table--;
  }

  /* 廣播玩家離桌訊息 (206 MSG_PLAYER_LEAVE) */
  payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "user_id", player_id);
  cJSON_AddNumberToObject(payload, "count", player_in_table);
  broadcast_table_json(player_id, MSG_PLAYER_LEAVE, payload);
  cJSON_Delete(payload);

  snprintf(msg_buf, sizeof(msg_buf), "%s 離開此桌，目前人數剩下 %d 人",
           player[player_id].name, player_in_table);
  display_comment(msg_buf);
  if (player[player_id].sockfd >= 0) {
    if (player[player_id].sockfd < FD_SETSIZE) {
      FD_CLR(player[player_id].sockfd, &afds);
    }
    close(player[player_id].sockfd);
    player[player_id].sockfd = -1;
  }
  player[player_id].in_table = 0;
  if (player[player_id].sit >= 1 && player[player_id].sit <= 4) {
    table[player[player_id].sit] = 0;
  }
}

void close_join() {
  in_join = 0;
  if (table_sockfd >= 0) {
    send_json(table_sockfd, MSG_LEAVE, NULL);
    if (table_sockfd < FD_SETSIZE) {
      FD_CLR(table_sockfd, &afds);
    }
    close(table_sockfd);
    table_sockfd = -1;
  }
}

void close_serv() {
  in_serv = 0;
  /* 逐一通知並關閉所有入桌客戶端（索引 1 為桌長本人，故自 2 起算） */
  for (int i = 2; i < MAX_PLAYER; i++) {
    if (player[i].in_table) {
      send_json(player[i].sockfd, MSG_LEADER_LEAVE, NULL);
      close_client(i);
    }
  }
  /* 關閉監聽 Socket 並重設描述符，防止 FD 洩漏 */
  if (serv_sockfd >= 0) {
    if (serv_sockfd < FD_SETSIZE) {
      FD_CLR(serv_sockfd, &afds);
    }
    close(serv_sockfd);
    serv_sockfd = -1;
  }
}

/* 訊號攔截與正常結束清理函式 */
int leave() {
  if (gps_sockfd >= 0) {
    send_json(gps_sockfd, MSG_LEAVE, NULL);
    close(gps_sockfd);
    gps_sockfd = -1;
  }
  if (in_join) close_join();
  if (in_serv) close_serv();
  endwin();
  exit(0);
}
