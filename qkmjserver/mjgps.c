#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

/*
 * QKMJ GPS 伺服器主程式 (mjgps)
 */
#include "mjgps.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <locale.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#if defined(__has_include)
#if __has_include(<crypt.h>)
#include <crypt.h>
#endif
#endif

#include "logger.h"
#include "mongo.h"
#include "protocol.h"
#include "protocol_def.h"
#include "session_manager.h"
#include "user_repo.h"

#ifndef GIT_HASH
#define GIT_HASH "unknown"
#endif

#define MJGPS_VERSION "2.00 AI"
#define ADMIN_USER "mjgps"
#define MIN_JOIN_MONEY 0 /* 若允許負債入桌可改為 -999999 */
#define SERVER_ID_MAX_LEN 128
#define SESSION_HEARTBEAT_INTERVAL_SEC 30

/* 全域變數 */
volatile sig_atomic_t timeup = 0;
int login_limit;
int gps_port;
char number_map[20][5] = {"０", "１", "２", "３", "４",
                          "５", "６", "７", "８", "９"};

int gps_sockfd = -1;
char climark[30];
static char server_id[SERVER_ID_MAX_LEN];
struct player_info player[MAX_PLAYER];
struct rlimit fd_limit;

/* 產生本伺服器行程專屬識別碼（格式：<hostname>:<pid>） */
static void init_server_id(void) {
  char hostname[96];
  if (gethostname(hostname, sizeof(hostname) - 1) != 0) {
    strncpy(hostname, "gps-server", sizeof(hostname) - 1);
  }
  hostname[sizeof(hostname) - 1] = '\0';
  if (hostname[0] == '\0') {
    strncpy(hostname, "gps-server", sizeof(hostname) - 1);
    hostname[sizeof(hostname) - 1] = '\0';
  }
  snprintf(server_id, sizeof(server_id), "%s:%ld", hostname, (long)getpid());
}

/* 更新線上玩家的 MongoDB 工作階段狀態並同步心跳時間戳記 */
static void update_player_session_status(int player_id, const char* status,
                                         const char* table_leader) {
  if (player_id < 1 || player_id >= MAX_PLAYER ||
      player[player_id].login != 2 || player[player_id].name[0] == '\0') {
    return;
  }
  if (!session_update_status(player[player_id].name, status, table_leader)) {
    LOG_WARN("Failed to update session status (%s) for %s", status,
             player[player_id].name);
  }
  player[player_id].last_heartbeat = time(NULL);
}

/* 從資料庫重新讀取玩家資料並同步線上快取金額 */
static bool sync_player_money_from_db(const char* name, int player_id) {
  struct player_record rec;
  if (!user_repo_find_by_name(name, &rec)) {
    return false;
  }
  if (player[player_id].id == rec.id) {
    player[player_id].money = rec.money;
  }
  return true;
}

/* 記錄本機網路介面 IP 位址 */
static void log_local_ips(void) {
  struct ifaddrs* ifaddr = NULL;
  struct ifaddrs* ifa = NULL;
  char host[NI_MAXHOST];

  if (getifaddrs(&ifaddr) == -1) {
    LOG_ERROR("getifaddrs failed");
    return;
  }

  for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
    if (ifa->ifa_addr == NULL || ifa->ifa_addr->sa_family != AF_INET) {
      continue;
    }
    if (ifa->ifa_flags & IFF_LOOPBACK) {
      continue;
    }

    if (getnameinfo(ifa->ifa_addr, sizeof(struct sockaddr_in), host, NI_MAXHOST,
                    NULL, 0, NI_NUMERICHOST) == 0) {
      LOG_INFO("Local IP (%s): %s", ifa->ifa_name, host);
    }
  }
  freeifaddrs(ifaddr);
}

/* JSON 欄位安全擷取輔助函式 */
static const char* j_str(const cJSON* json, const char* name) {
  if (json == NULL) {
    return "";
  }
  const cJSON* item = cJSON_GetObjectItem(json, name);
  const char* val = cJSON_GetStringValue(item);
  return val != NULL ? val : "";
}

static int j_int(const cJSON* json, const char* name) {
  if (json == NULL) {
    return 0;
  }
  const cJSON* item = cJSON_GetObjectItem(json, name);
  return (item != NULL && cJSON_IsNumber(item)) ? item->valueint : 0;
}

static double j_double(const cJSON* json, const char* name) {
  if (json == NULL) {
    return 0.0;
  }
  const cJSON* item = cJSON_GetObjectItem(json, name);
  return (item != NULL && cJSON_IsNumber(item)) ? item->valuedouble : 0.0;
}

/* 組合使用者來源位址字串（username@host 或 host） */
static void format_login_from(int player_id, char* buf, size_t buf_size) {
  const char* host = lookup(&(player[player_id].addr));
  if (player[player_id].username[0] != '\0') {
    snprintf(buf, buf_size, "%s@%s", player[player_id].username, host);
  } else {
    snprintf(buf, buf_size, "%s", host);
  }
}

/* 檢查指令是否為未登入前允許的驗證階段指令 */
static int is_pre_auth_command(int msg_id) {
  switch (msg_id) {
    case MSG_GET_USERNAME:
    case MSG_CHECK_VERSION:
    case MSG_LOGIN:
    case MSG_CHECK_PASSWORD:
    case MSG_CREATE_ACCOUNT:
    case MSG_KILL_DUPLICATE:
    case MSG_LEAVE:
      return 1;
    default:
      return 0;
  }
}

/* 傳送文字訊息給指定連線玩家 */
void display_msg(int player_id, const char* msg) {
  if (player_id < 1 || player_id >= MAX_PLAYER || player[player_id].sockfd < 0) {
    return;
  }
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg ? msg : "");
  send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
}

/* 列出目前線上所有已完成登入的玩家 */
void list_player(int fd) {
  int i;
  char msg_buf[1000];
  int total_num = 0;
  size_t len = 0;
  cJSON* payload;

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "-------------    目前上線使用者    --------------- ");
  send_json(fd, MSG_TEXT_MESSAGE, payload);

  msg_buf[0] = '\0';
  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login == 2) {
      size_t name_len = strlen(player[i].name);
      total_num++;
      if (len > 0 && (len + name_len) > 50) {
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", msg_buf);
        send_json(fd, MSG_TEXT_MESSAGE, payload);
        len = 0;
        msg_buf[0] = '\0';
      }
      int written =
          snprintf(msg_buf + len, sizeof(msg_buf) - len, "%s  ", player[i].name);
      if (written > 0) {
        len += ((size_t)written < sizeof(msg_buf) - len)
                   ? (size_t)written
                   : (sizeof(msg_buf) - len - 1);
      }
    }
  }

  /* 補送迴圈結束後緩衝區內剩餘的使用者名單 */
  if (msg_buf[0] != '\0') {
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", msg_buf);
    send_json(fd, MSG_TEXT_MESSAGE, payload);
  }

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "--------------------------------------------------");
  send_json(fd, MSG_TEXT_MESSAGE, payload);

  snprintf(msg_buf, sizeof(msg_buf), "共 %d 人", total_num);
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg_buf);
  send_json(fd, MSG_TEXT_MESSAGE, payload);
}

/* 列出牌桌列表（mode=1 全部牌桌，mode=2 僅未滿牌桌） */
void list_table(int fd, int mode) {
  int i;
  char msg_buf[1000];
  int total_num = 0;
  cJSON* payload;

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", "   桌長       人數  附註");
  send_json(fd, MSG_TEXT_MESSAGE, payload);
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "--------------------------------------------------");
  send_json(fd, MSG_TEXT_MESSAGE, payload);

  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login && player[i].serv > 0) {
      if (player[i].serv > 4) {
        if (player[i].serv == 5) {
          LOG_ERROR("SERV=5");
        } else {
          LOG_ERROR("LIST TABLE ERROR! serv=%d", player[i].serv);
          close_id(i);
          continue;
        }
      }
      if (mode == 2 && player[i].serv >= 4) {
        continue;
      }
      total_num++;
      const char* count_str =
          (player[i].serv >= 0 && player[i].serv < 10)
              ? number_map[player[i].serv]
              : "?";
      snprintf(msg_buf, sizeof(msg_buf), "   %-10s %-4s  %s", player[i].name,
               count_str, player[i].note);

      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "text", msg_buf);
      send_json(fd, MSG_TEXT_MESSAGE, payload);
    }
  }

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "--------------------------------------------------");
  send_json(fd, MSG_TEXT_MESSAGE, payload);

  snprintf(msg_buf, sizeof(msg_buf), "共 %d 桌", total_num);
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg_buf);
  send_json(fd, MSG_TEXT_MESSAGE, payload);
}

/* 查詢指定玩家戰績與排名 */
void list_stat(int fd, const char* name) {
  char msg_buf[1000];
  char msg_buf1[1000];
  char order_buf[30];
  int total_num = 0;
  int order = 1;
  cJSON* payload;
  struct player_record rec;

  if (!user_repo_find_by_name(name, &rec)) {
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", "找不到這個人!");
    send_json(fd, MSG_TEXT_MESSAGE, payload);
    return;
  }
  snprintf(msg_buf, sizeof(msg_buf), "◇名稱:%s ", rec.name);

  if (rec.game_count >= 16) {
    /* 計算已玩局數 >= 16 且金額較高的玩家數，藉此計算名次 */
    int64_t higher_count = user_repo_count_ranked(16, rec.money, true);
    order = (higher_count >= 0) ? (int)higher_count + 1 : 1;

    /* 計算已玩局數 >= 16 的總玩家數 */
    int64_t qualified_count = user_repo_count_ranked(16, 0, false);
    total_num = (qualified_count >= 0) ? (int)qualified_count : 0;
  }

  if (rec.game_count < 16) {
    strncpy(order_buf, "無", sizeof(order_buf) - 1);
    order_buf[sizeof(order_buf) - 1] = '\0';
  } else {
    snprintf(order_buf, sizeof(order_buf), "%d/%d", order, total_num);
  }
  snprintf(msg_buf1, sizeof(msg_buf1),
           "◇金額:%ld 排名:%s 上線次數:%d 已玩局數:%d", rec.money,
           order_buf, rec.login_count, rec.game_count);

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg_buf);
  send_json(fd, MSG_TEXT_MESSAGE, payload);
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg_buf1);
  send_json(fd, MSG_TEXT_MESSAGE, payload);
}

/* 查詢指定牌桌內的成員 */
void who(int fd, const char* name) {
  char msg_buf[1000];
  int i;
  int serv_id = -1;
  size_t len = 0;
  cJSON* payload;

  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login && player[i].serv) {
      if (strcmp(player[i].name, name) == 0) {
        serv_id = i;
        break;
      }
    }
  }
  if (serv_id == -1) {
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", "找不到此桌");
    send_json(fd, MSG_TEXT_MESSAGE, payload);
    return;
  }

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "----------------   此桌使用者   ------------------");
  send_json(fd, MSG_TEXT_MESSAGE, payload);

  msg_buf[0] = '\0';
  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].join == serv_id) {
      size_t name_len = strlen(player[i].name);
      if (len > 0 && (len + name_len) > 53) {
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", msg_buf);
        send_json(fd, MSG_TEXT_MESSAGE, payload);
        len = 0;
        msg_buf[0] = '\0';
      }
      int written = snprintf(msg_buf + len, sizeof(msg_buf) - len, "%s   ",
                             player[i].name);
      if (written > 0) {
        len += ((size_t)written < sizeof(msg_buf) - len)
                   ? (size_t)written
                   : (sizeof(msg_buf) - len - 1);
      }
    }
  }
  if (msg_buf[0] != '\0') {
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", msg_buf);
    send_json(fd, MSG_TEXT_MESSAGE, payload);
  }
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "--------------------------------------------------");
  send_json(fd, MSG_TEXT_MESSAGE, payload);
}

/* 列出目前大廳閒置中的使用者 */
void lurker(int fd) {
  int i;
  int total_num = 0;
  char msg_buf[1000];
  size_t len = 0;
  cJSON* payload;

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "-------------   目前閒置之使用者   --------------- ");
  send_json(fd, MSG_TEXT_MESSAGE, payload);

  msg_buf[0] = '\0';
  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login == 2 && (player[i].join == 0 && player[i].serv == 0)) {
      size_t name_len = strlen(player[i].name);
      total_num++;
      if (len > 0 && (len + name_len) > 53) {
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", msg_buf);
        send_json(fd, MSG_TEXT_MESSAGE, payload);
        len = 0;
        msg_buf[0] = '\0';
      }
      int written =
          snprintf(msg_buf + len, sizeof(msg_buf) - len, "%s  ", player[i].name);
      if (written > 0) {
        len += ((size_t)written < sizeof(msg_buf) - len)
                   ? (size_t)written
                   : (sizeof(msg_buf) - len - 1);
      }
    }
  }
  if (msg_buf[0] != '\0') {
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", msg_buf);
    send_json(fd, MSG_TEXT_MESSAGE, payload);
  }
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text",
                          "--------------------------------------------------");
  send_json(fd, MSG_TEXT_MESSAGE, payload);

  snprintf(msg_buf, sizeof(msg_buf), "共 %d 人", total_num);
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg_buf);
  send_json(fd, MSG_TEXT_MESSAGE, payload);
}

/* 查詢指定玩家目前所在狀態或最後連線時間 */
void find_user(int fd, const char* name) {
  char msg_buf[1000];
  int id;
  cJSON* payload;

  id = find_user_name(name);
  if (id > 0 && id < MAX_PLAYER && player[id].login == 2) {
    if (player[id].join == 0 && player[id].serv == 0) {
      snprintf(msg_buf, sizeof(msg_buf), "◇%s 閒置中", name);
      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "text", msg_buf);
      send_json(fd, MSG_TEXT_MESSAGE, payload);
    }
    if (player[id].join > 0 && player[id].join < MAX_PLAYER) {
      snprintf(msg_buf, sizeof(msg_buf), "◇%s 在 %s 桌內", name,
               player[player[id].join].name);
      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "text", msg_buf);
      send_json(fd, MSG_TEXT_MESSAGE, payload);
    }
    if (player[id].serv) {
      snprintf(msg_buf, sizeof(msg_buf), "◇%s 在 %s 桌內", name,
               player[id].name);
      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "text", msg_buf);
      send_json(fd, MSG_TEXT_MESSAGE, payload);
    }
    return;
  }

  struct player_record rec;
  if (!user_repo_find_by_name(name, &rec)) {
    snprintf(msg_buf, sizeof(msg_buf), "◇沒有 %s 這個人", name);
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", msg_buf);
    send_json(fd, MSG_TEXT_MESSAGE, payload);
  } else {
    char time_buf[32];
    snprintf(msg_buf, sizeof(msg_buf), "◇%s 不在線上", name);
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", msg_buf);
    send_json(fd, MSG_TEXT_MESSAGE, payload);

    if (ctime_r(&rec.last_login_time, time_buf) != NULL) {
      time_buf[strcspn(time_buf, "\n")] = '\0';
      snprintf(msg_buf, sizeof(msg_buf), "◇上次連線時間: %s", time_buf);
    } else {
      snprintf(msg_buf, sizeof(msg_buf), "◇上次連線時間: 未知");
    }
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text", msg_buf);
    send_json(fd, MSG_TEXT_MESSAGE, payload);
  }
}

/* 管理員全伺服器廣播訊息 */
void broadcast(int player_id, const char* msg) {
  int i;
  cJSON* payload;

  if (strcmp(player[player_id].name, ADMIN_USER) != 0) {
    return;
  }
  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login == 2) {
      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "text", msg);
      send_json(player[i].sockfd, MSG_TEXT_MESSAGE, payload);
    }
  }
}

/* 傳送私訊給指定線上玩家 */
void send_msg(int player_id, char* msg) {
  char* saveptr = NULL;
  char* target_name;
  const char* body;
  int i;
  char msg_buf[1100];
  cJSON* payload;

  if (msg == NULL) {
    return;
  }

  /* 訊息格式："name message" */
  target_name = strtok_r(msg, " ", &saveptr);
  if (target_name == NULL) {
    return;
  }
  body = (saveptr != NULL) ? saveptr : "";

  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login == 2 && strcmp(player[i].name, target_name) == 0) {
      snprintf(msg_buf, sizeof(msg_buf), "*%s* %s", player[player_id].name,
               body);
      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "text", msg_buf);
      send_json(player[i].sockfd, MSG_TEXT_MESSAGE, payload);
      return;
    }
  }

  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", "找不到這個人");
  send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
}

/* 邀請指定線上玩家加入目前牌桌 */
void invite(int player_id, const char* name) {
  int i;
  char msg_buf[1000];
  cJSON* payload;

  const char* table_name =
      (player[player_id].join > 0 && player[player_id].join < MAX_PLAYER)
          ? player[player[player_id].join].name
          : player[player_id].name;

  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login == 2 && strcmp(player[i].name, name) == 0) {
      snprintf(msg_buf, sizeof(msg_buf), "%s 邀請你加入 %s",
               player[player_id].name, table_name);
      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "text", msg_buf);
      send_json(player[i].sockfd, MSG_TEXT_MESSAGE, payload);
      return;
    }
  }
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", "找不到這個人");
  send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
}

/* 初始化伺服器監聽 Socket */
void init_socket(void) {
  struct sockaddr_in serv_addr;
  int on = 1;

  if ((gps_sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
    LOG_FATAL("Server: cannot open stream socket: %s", strerror(errno));
    exit(1);
  }

  memset(&serv_addr, 0, sizeof(serv_addr));
  serv_addr.sin_family = AF_INET;
  serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);
  serv_addr.sin_port = htons((uint16_t)gps_port);
  setsockopt(gps_sockfd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

  if (bind(gps_sockfd, (struct sockaddr*)&serv_addr, sizeof(serv_addr)) < 0) {
    LOG_FATAL("server: cannot bind local address on port %d: %s", gps_port,
              strerror(errno));
    exit(1);
  }
  if (listen(gps_sockfd, 128) < 0) {
    LOG_FATAL("server: listen failed: %s", strerror(errno));
    exit(1);
  }
  LOG_INFO("Listen for client on port %d...", gps_port);
}

/* 反查客戶端主機名稱或 IP 字串 */
const char* lookup(struct sockaddr_in* cli_addrp) {
  struct hostent* hp;
  const char* hostname;

  if (cli_addrp == NULL) {
    return "unknown";
  }

  hp = gethostbyaddr((const char*)&cli_addrp->sin_addr, sizeof(struct in_addr),
                     cli_addrp->sin_family);

  if (hp != NULL && hp->h_name != NULL) {
    hostname = hp->h_name;
  } else {
    hostname = inet_ntoa(cli_addrp->sin_addr);
    if (hostname == NULL) {
      hostname = "unknown";
    }
  }
  return hostname;
}

/* 初始化所有玩家連線欄位 */
void init_variable(void) {
  int i;

  for (i = 0; i < MAX_PLAYER; i++) {
    memset(&player[i], 0, sizeof(player[i]));
    player[i].sockfd = -1;
    player[i].type = 16;
  }
}

/* 新增玩家帳號並寫入 MongoDB，成功時將新紀錄輸出至 out_rec */
int add_user(int player_id, const char* name, const char* passwd,
             struct player_record* out_rec) {
  int64_t new_id;
  const char* hashed_pw;
  struct player_record rec;

  if (name == NULL || name[0] == '\0' || passwd == NULL || passwd[0] == '\0') {
    LOG_WARN("add_user rejected: empty username or password");
    return 0;
  }

  if (!check_user(player_id)) {
    return 0;
  }

  hashed_pw = genpasswd(passwd);
  if (hashed_pw == NULL || hashed_pw[0] == '\0') {
    LOG_ERROR("Failed to hash password for user [%s]", name);
    return 0;
  }

  new_id = user_repo_next_id();
  if (new_id < 0) {
    LOG_ERROR("Failed to generate user ID");
    return 0;
  }

  memset(&rec, 0, sizeof(rec));
  rec.id = (unsigned int)new_id;
  strncpy(rec.name, name, sizeof(rec.name) - 1);
  rec.name[sizeof(rec.name) - 1] = '\0';
  strncpy(rec.password, hashed_pw, sizeof(rec.password) - 1);
  rec.password[sizeof(rec.password) - 1] = '\0';
  rec.money = DEFAULT_MONEY;
  rec.level = 0;
  rec.login_count = 1;
  rec.game_count = 0;
  time(&rec.regist_time);
  rec.last_login_time = rec.regist_time;
  format_login_from(player_id, rec.last_login_from,
                    sizeof(rec.last_login_from));

  if (!user_repo_save(&rec)) {
    LOG_ERROR("Failed to save new user [%s] to MongoDB", name);
    return 0;
  }
  if (out_rec != NULL) {
    *out_rec = rec;
  }
  return 1;
}

/* 檢查玩家是否列於黑名單 */
int check_user(int player_id) {
  char from[80];
  char email[120];
  const char* host = lookup(&(player[player_id].addr));

  strncpy(from, host, sizeof(from) - 1);
  from[sizeof(from) - 1] = '\0';
  snprintf(email, sizeof(email), "%s@%s", player[player_id].username, from);

  bson_t* query = BCON_NEW("pattern", "{", "$in", "[", BCON_UTF8(email),
                           BCON_UTF8(player[player_id].username), "]", "}");
  int64_t count = mongo_count_documents(MONGO_DB_NAME, "badusers", query);
  bson_destroy(query);

  if (count > 0) {
    display_msg(player_id, "你已被限制進入");
    return 0;
  }
  return 1;
}

/* 從 MongoDB 讀取系統公告（依 date 欄位降冪排序）並傳送給客戶端 */
void print_news(int fd) {
  bson_t* query = bson_new();
  bson_t* opts = BCON_NEW("sort", "{", "date", BCON_INT32(-1), "}");
  mongoc_cursor_t* cursor =
      mongo_find_documents_with_opts(MONGO_DB_NAME, "news", query, opts);
  const bson_t* doc;
  cJSON* payload;

  if (cursor != NULL) {
    while (mongoc_cursor_next(cursor, &doc)) {
      bson_iter_t iter;
      if (bson_iter_init_find(&iter, doc, "content") &&
          BSON_ITER_HOLDS_UTF8(&iter)) {
        const char* content = bson_iter_utf8(&iter, NULL);
        if (content != NULL) {
          payload = cJSON_CreateObject();
          cJSON_AddStringToObject(payload, "text", content);
          send_json(fd, MSG_TEXT_MESSAGE, payload);
        }
      }
    }
    mongoc_cursor_destroy(cursor);
  }
  bson_destroy(opts);
  bson_destroy(query);
}

/* 完成使用者驗證並進入大廳 */
void welcome_user(int player_id, const struct player_record* rec) {
  char msg_buf[1000];
  cJSON* payload;

  if (rec == NULL) {
    return;
  }

  if (strcmp(player[player_id].version, "093") < 0 ||
      player[player_id].version[0] == '\0') {
    payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text",
                            "請使用 QKMJ Ver 0.93 Beta 以上版本上線");
    send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
    send_json(player[player_id].sockfd, MSG_VERSION_ERROR, NULL);
    return;
  }
  snprintf(msg_buf, sizeof(msg_buf),
           "★★★★★　歡迎 %s 來到ＱＫ麻將  ★★★★★",
           player[player_id].name);
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg_buf);
  send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);

  print_news(player[player_id].sockfd);

  player[player_id].id = rec->id;
  player[player_id].money = rec->money;
  player[player_id].login = 2;

  if (!session_create(player[player_id].name, server_id,
                      inet_ntoa(player[player_id].addr.sin_addr),
                      player[player_id].money)) {
    LOG_WARN("Failed to create session for %s", player[player_id].name);
  }
  player[player_id].last_heartbeat = time(NULL);

  player[player_id].note[0] = '\0';
  show_online_users(player_id);
  list_stat(player[player_id].sockfd, player[player_id].name);
  send_json(player[player_id].sockfd, MSG_WELCOME, NULL);

  /* 120 同步玩家金額 */
  update_client_money(player_id);

  player[player_id].input_mode = CMD_MODE;
}

/* 顯示目前上線與註冊總人數 */
void show_online_users(int player_id) {
  char msg_buf[1000];
  int total_num = 0;
  int online_num = 0;
  int i;
  cJSON* payload;

  int64_t db_count = user_repo_count_all();
  total_num = (db_count >= 0) ? (int)db_count : 0;

  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login == 2) {
      online_num++;
    }
  }
  snprintf(msg_buf, sizeof(msg_buf),
           "◇目前上線人數: %d 人       註冊人數: %d 人", online_num,
           total_num);
  payload = cJSON_CreateObject();
  cJSON_AddStringToObject(payload, "text", msg_buf);
  send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
}

/* 重新傳送大廳狀態資訊 */
void show_current_state(int player_id) {
  show_online_users(player_id);
  list_stat(player[player_id].sockfd, player[player_id].name);
  send_json(player[player_id].sockfd, MSG_WELCOME, NULL);
  update_client_money(player_id);
}

/* 傳送目前金額與帳號編號給客戶端 */
void update_client_money(int player_id) {
  cJSON* payload = cJSON_CreateObject();
  cJSON_AddNumberToObject(payload, "user_id", player[player_id].id);
  cJSON_AddNumberToObject(payload, "money", player[player_id].money);
  send_json(player[player_id].sockfd, MSG_UPDATE_MONEY, payload);
}

/* 依玩家名稱尋找對應的線上槽位編號 */
int find_user_name(const char* name) {
  int i;

  if (name == NULL || name[0] == '\0') {
    return -1;
  }
  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login && strcmp(player[i].name, name) == 0) {
      return i;
    }
  }
  return -1;
}

/* 關閉玩家連線並記錄日誌 */
void close_id(int player_id) {
  if (player_id < 1 || player_id >= MAX_PLAYER) {
    return;
  }
  const char* peer = lookup(&(player[player_id].addr));
  close_connection(player_id);
  LOG_INFO("Connection to %s closed", peer);
}

/* 釋放玩家連線資源並清理所屬牌桌狀態 */
void close_connection(int player_id) {
  if (player_id < 1 || player_id >= MAX_PLAYER) {
    return;
  }
  if (player[player_id].login == 2) {
    session_destroy(player[player_id].name);
  }
  if (player[player_id].sockfd >= 0) {
    close(player[player_id].sockfd);
    player[player_id].sockfd = -1;
  }
  if (player[player_id].join > 0 && player[player_id].join < MAX_PLAYER &&
      player[player[player_id].join].serv > 0) {
    player[player[player_id].join].serv--;
  }
  /* 若離線者為桌長，清除所有加入此桌玩家的殘留 join 參照並恢復大廳狀態 */
  if (player[player_id].serv > 0) {
    for (int i = 1; i < MAX_PLAYER; i++) {
      if (player[i].join == player_id) {
        player[i].join = 0;
        update_player_session_status(i, SESSION_STATUS_LOBBY, NULL);
      }
    }
  }

  player[player_id].login = 0;
  player[player_id].id = 0;
  player[player_id].money = 0;
  player[player_id].serv = 0;
  player[player_id].join = 0;
  player[player_id].port = 0;
  player[player_id].is_ai = 0;
  player[player_id].last_heartbeat = 0;
  player[player_id].version[0] = '\0';
  player[player_id].note[0] = '\0';
  player[player_id].name[0] = '\0';
  player[player_id].username[0] = '\0';
}

/* 關閉所有連線並終止伺服器 */
void shutdown_server(void) {
  int i;

  for (i = 1; i < MAX_PLAYER; i++) {
    if (player[i].login && player[i].sockfd >= 0) {
      shutdown(player[i].sockfd, SHUT_RDWR);
      close(player[i].sockfd);
      player[i].sockfd = -1;
    }
  }
  if (server_id[0] != '\0') {
    session_destroy_by_server(server_id);
  }
  session_mgmt_cleanup();
  LOG_WARN("QKMJ Server shutdown");
  mongo_disconnect();
  exit(0);
}

/* 接受新客戶端連線並檢查伺服器人數上限 */
static void handle_new_connection(void) {
  int player_num;

  for (player_num = 1; player_num < MAX_PLAYER; player_num++) {
    if (!player[player_num].login) {
      break;
    }
  }

  /* 伺服器槽位已滿時，accept 至暫存 fd 並立即關閉，避免寫入越界 */
  if (player_num >= MAX_PLAYER) {
    struct sockaddr_in tmp_addr;
    socklen_t tmp_len = sizeof(tmp_addr);
    int tmp_fd = accept(gps_sockfd, (struct sockaddr*)&tmp_addr, &tmp_len);
    if (tmp_fd >= 0) {
      LOG_WARN("Server full (MAX_PLAYER=%d): rejecting connection from %s",
               MAX_PLAYER, inet_ntoa(tmp_addr.sin_addr));
      close(tmp_fd);
    } else {
      LOG_WARN("Server full (MAX_PLAYER=%d) and accept failed: %s", MAX_PLAYER,
               strerror(errno));
    }
    return;
  }

  int player_id = player_num;
  socklen_t alen = sizeof(player[player_id].addr);
  int client_fd =
      accept(gps_sockfd, (struct sockaddr*)&player[player_id].addr, &alen);
  if (client_fd < 0) {
    LOG_ERROR("accept failed: %s", strerror(errno));
    return;
  }

  player[player_id].sockfd = client_fd;
  int flags = fcntl(client_fd, F_GETFL, 0);
  if (flags >= 0) {
    fcntl(client_fd, F_SETFL, flags | O_NONBLOCK);
  }
  player[player_id].login = 1;

  strncpy(climark, lookup(&(player[player_id].addr)), sizeof(climark) - 1);
  climark[sizeof(climark) - 1] = '\0';
  LOG_INFO("Connected with %s", climark);

  if (player_id > login_limit) {
    cJSON* payload = cJSON_CreateObject();
    cJSON_AddStringToObject(payload, "text",
                            "對不起,目前使用人數超過上限, 請稍後再進來.");
    send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
    print_news(player[player_id].sockfd);
    close_id(player_id);
  }
}

/* 處理單一客戶端指令封包（集中執行登入驗證檢查） */
static void handle_player_message(int player_id, int msg_id, cJSON* data) {
  int i;
  char msg_buf[1000];
  cJSON* payload = NULL;

  LOG_DEBUG("Player [%s](%d) sent CMD: %d", player[player_id].name, player_id,
            msg_id);

  /* 強制登入驗證：未完成登入 (login != 2) 僅允許驗證前指令 */
  if (player[player_id].login != 2 && !is_pre_auth_command(msg_id)) {
    LOG_WARN(
        "Unauthorized command %d from unauthenticated player_id=%d (login=%d)",
        msg_id, player_id, player[player_id].login);
    close_id(player_id);
    return;
  }

  switch (msg_id) {
    case MSG_GET_USERNAME: /* 99 */
      strncpy(player[player_id].username, j_str(data, "username"),
              sizeof(player[player_id].username) - 1);
      player[player_id].username[sizeof(player[player_id].username) - 1] = '\0';
      break;

    case MSG_CHECK_VERSION: /* 100 */
      strncpy(player[player_id].version, j_str(data, "version"),
              sizeof(player[player_id].version) - 1);
      player[player_id].version[sizeof(player[player_id].version) - 1] = '\0';
      break;

    case MSG_LOGIN: /* 101 */ {
      /* 僅允許尚未登入 (login == 1) 狀態設定名稱，防止已登入者冒用他人帳號 */
      if (player[player_id].login != 1) {
        LOG_WARN("MSG_LOGIN rejected: invalid state=%d for player_id=%d",
                 player[player_id].login, player_id);
        break;
      }
      const char* name = j_str(data, "name");
      size_t name_len = strlen(name);
      int invalid_name = (name_len == 0);
      for (size_t k = 0; k < name_len; k++) {
        unsigned char ch = (unsigned char)name[k];
        if (ch <= 32 || ch == 127) {
          invalid_name = 1;
          break;
        }
      }
      if (invalid_name) {
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", "Invalid username!");
        send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
        close_id(player_id);
        return;
      }

      strncpy(player[player_id].name, name, sizeof(player[player_id].name) - 1);
      player[player_id].name[sizeof(player[player_id].name) - 1] = '\0';

      if (user_repo_find_by_name(player[player_id].name, NULL)) {
        send_json(player[player_id].sockfd, MSG_LOGIN_OK, NULL);
      } else {
        send_json(player[player_id].sockfd, MSG_NEW_USER, NULL);
      }
      break;
    }

    case MSG_CHECK_PASSWORD: /* 102 */ {
      struct player_record rec;
      if (player[player_id].login != 1 || player[player_id].name[0] == '\0') {
        LOG_WARN("MSG_CHECK_PASSWORD rejected: invalid state=%d player_id=%d",
                 player[player_id].login, player_id);
        break;
      }
      if (user_repo_find_by_name(player[player_id].name, &rec)) {
        if (checkpasswd(rec.password, j_str(data, "password"))) {
          int find_duplicated = 0;
          for (i = 1; i < MAX_PLAYER; i++) {
            if ((player[i].login == 2 || player[i].login == 3) &&
                strcmp(player[i].name, player[player_id].name) == 0) {
              send_json(player[player_id].sockfd, MSG_DUPLICATE_LOGIN, NULL);
              player[player_id].login = 3;
              find_duplicated = 1;
              break;
            }
          }
          if (find_duplicated) {
            break;
          }

          time(&rec.last_login_time);
          format_login_from(player_id, rec.last_login_from,
                            sizeof(rec.last_login_from));
          rec.login_count++;
          if (!user_repo_save(&rec)) {
            LOG_ERROR("Failed to update login record for [%s]", rec.name);
          }
          if (check_user(player_id)) {
            welcome_user(player_id, &rec);
          } else {
            close_id(player_id);
          }
        } else {
          LOG_WARN("Login Failed: User [%s] from IP [%s]",
                   player[player_id].name,
                   inet_ntoa(player[player_id].addr.sin_addr));
          send_json(player[player_id].sockfd, MSG_PASSWORD_FAIL, NULL);
        }
      } else {
        send_json(player[player_id].sockfd, MSG_PASSWORD_FAIL, NULL);
      }
      break;
    }

    case MSG_CREATE_ACCOUNT: /* 103 */ {
      struct player_record rec;
      if (player[player_id].login != 1 || player[player_id].name[0] == '\0') {
        LOG_WARN("MSG_CREATE_ACCOUNT rejected: invalid state=%d player_id=%d",
                 player[player_id].login, player_id);
        close_id(player_id);
        break;
      }
      /* 防止覆寫或重複建立已存在帳號 */
      if (user_repo_find_by_name(player[player_id].name, NULL)) {
        LOG_WARN("MSG_CREATE_ACCOUNT rejected: user [%s] already exists",
                 player[player_id].name);
        display_msg(player_id, "此帳號已存在!");
        close_id(player_id);
        break;
      }
      if (!add_user(player_id, player[player_id].name,
                    j_str(data, "password"), &rec)) {
        close_id(player_id);
        break;
      }
      welcome_user(player_id, &rec);
      break;
    }

    case MSG_CHANGE_PASSWORD: /* 104 */ {
      struct player_record rec;
      if (!user_repo_find_by_name(player[player_id].name, &rec)) {
        LOG_WARN("MSG_CHANGE_PASSWORD: user [%s] not found",
                 player[player_id].name);
        break;
      }
      const char* new_hash = genpasswd(j_str(data, "new_password"));
      if (new_hash == NULL || new_hash[0] == '\0') {
        LOG_WARN("MSG_CHANGE_PASSWORD: invalid password for [%s]",
                 player[player_id].name);
        break;
      }
      strncpy(rec.password, new_hash, sizeof(rec.password) - 1);
      rec.password[sizeof(rec.password) - 1] = '\0';
      if (!user_repo_save(&rec)) {
        LOG_ERROR("MSG_CHANGE_PASSWORD: failed to save password for [%s]",
                  player[player_id].name);
      }
      break;
    }

    case MSG_KILL_DUPLICATE: /* 105 */ {
      struct player_record rec;
      if (player[player_id].login == 3 &&
          user_repo_find_by_name(player[player_id].name, &rec)) {
        for (i = 1; i < MAX_PLAYER; i++) {
          if ((player[i].login == 2 || player[i].login == 3) &&
              (i != player_id) &&
              strcmp(player[i].name, player[player_id].name) == 0) {
            close_id(i);
          }
        }
        time(&rec.last_login_time);
        format_login_from(player_id, rec.last_login_from,
                          sizeof(rec.last_login_from));
        rec.login_count++;
        if (!user_repo_save(&rec)) {
          LOG_ERROR("Failed to update login record for [%s]", rec.name);
        }
        if (check_user(player_id)) {
          welcome_user(player_id, &rec);
        } else {
          close_id(player_id);
        }
      }
      break;
    }

    case MSG_LIST_PLAYERS: /* 2 */
      list_player(player[player_id].sockfd);
      break;

    case MSG_LIST_TABLES: /* 3 */
      list_table(player[player_id].sockfd, 1);
      break;

    case MSG_SET_NOTE: /* 4 */
      strncpy(player[player_id].note, j_str(data, "note"),
              sizeof(player[player_id].note) - 1);
      player[player_id].note[sizeof(player[player_id].note) - 1] = '\0';
      break;

    case MSG_USER_INFO: /* 5 */
      show_online_users(player_id);
      list_stat(player[player_id].sockfd, j_str(data, "name"));
      break;

    case MSG_WHO_IN_TABLE: /* 6 */
      who(player[player_id].sockfd, j_str(data, "table_leader"));
      break;

    case MSG_BROADCAST: /* 7 */
      broadcast(player_id, j_str(data, "msg"));
      break;

    case MSG_INVITE: /* 8 */
      invite(player_id, j_str(data, "name"));
      break;

    case MSG_SEND_MESSAGE: /* 9 */ {
      char combined[1024];
      snprintf(combined, sizeof(combined), "%s %s", j_str(data, "to"),
               j_str(data, "msg"));
      send_msg(player_id, combined);
      break;
    }

    case MSG_LURKER_LIST: /* 10 */
      lurker(player[player_id].sockfd);
      break;

    case MSG_JOIN_TABLE: /* 11 */ {
      if (!sync_player_money_from_db(player[player_id].name, player_id)) {
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", "查無此人");
        send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
        break;
      }
      update_client_money(player_id);
      if (player[player_id].money <= MIN_JOIN_MONEY) {
        LOG_INFO("Join Table Denied: Player [%s] has insufficient funds (%ld)",
                 player[player_id].name, player[player_id].money);
        snprintf(msg_buf, sizeof(msg_buf),
                 "您的賭幣（%ld）不足，必須超過 %d 元才能加入牌桌",
                 player[player_id].money, MIN_JOIN_MONEY);
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", msg_buf);
        send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
        break;
      }
      const char* leader = j_str(data, "table_leader");
      for (i = 1; i < MAX_PLAYER; i++) {
        if (i != player_id && player[i].login == 2 && player[i].serv) {
          if (strcmp(player[i].name, leader) == 0) {
            if (player[i].serv >= 4) {
              LOG_INFO("Join Table Denied: Target table [%s] is full", leader);
              payload = cJSON_CreateObject();
              cJSON_AddStringToObject(payload, "text", "此桌人數已滿!");
              send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
              break;
            }

            if (player[player_id].join > 0 &&
                player[player_id].join < MAX_PLAYER &&
                player[player[player_id].join].serv > 0) {
              player[player[player_id].join].serv--;
            }
            if (player[player_id].serv > 0) {
              for (int k = 1; k < MAX_PLAYER; k++) {
                if (player[k].join == player_id) {
                  player[k].join = 0;
                  update_player_session_status(k, SESSION_STATUS_LOBBY, NULL);
                }
              }
            }

            payload = cJSON_CreateObject();
            cJSON_AddNumberToObject(payload, "user_id", player[player_id].id);
            cJSON_AddNumberToObject(payload, "money", player[player_id].money);
            send_json(player[i].sockfd, MSG_UPDATE_MONEY, payload);

            payload = cJSON_CreateObject();
            cJSON_AddStringToObject(payload, "name", player[player_id].name);
            send_json(player[i].sockfd, MSG_JOIN_NOTIFY, payload);

            payload = cJSON_CreateObject();
            cJSON_AddNumberToObject(payload, "status", 0);
            cJSON_AddStringToObject(payload, "ip",
                                    inet_ntoa(player[i].addr.sin_addr));
            cJSON_AddNumberToObject(payload, "port", player[i].port);
            send_json(player[player_id].sockfd, MSG_JOIN_INFO, payload);

            player[player_id].join = i;
            player[player_id].serv = 0;
            player[i].serv++;
            update_player_session_status(player_id, SESSION_STATUS_WAITING,
                                         player[i].name);
            break;
          }
        }
      }
      if (i == MAX_PLAYER) {
        payload = cJSON_CreateObject();
        cJSON_AddNumberToObject(payload, "status", 1);
        send_json(player[player_id].sockfd, MSG_JOIN_INFO, payload);
      }
      break;
    }

    case MSG_OPEN_TABLE: /* 12 */
      if (!sync_player_money_from_db(player[player_id].name, player_id)) {
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", "查無此人");
        send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
        break;
      }
      update_client_money(player_id);
      if (player[player_id].money <= MIN_JOIN_MONEY) {
        snprintf(msg_buf, sizeof(msg_buf),
                 "您的賭幣（%ld）不足，必須超過 %d 元才能開桌",
                 player[player_id].money, MIN_JOIN_MONEY);
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", msg_buf);
        send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
        break;
      }
      player[player_id].port = j_int(data, "port");
      if (player[player_id].join > 0 && player[player_id].join < MAX_PLAYER) {
        if (player[player[player_id].join].serv > 0) {
          player[player[player_id].join].serv--;
        }
        player[player_id].join = 0;
      }
      /* 清除原先加入此桌的玩家參照並恢復大廳狀態 */
      for (i = 1; i < MAX_PLAYER; i++) {
        if (player[i].join == player_id) {
          player[i].join = 0;
          update_player_session_status(i, SESSION_STATUS_LOBBY, NULL);
        }
      }
      player[player_id].serv = 1;
      update_player_session_status(player_id, SESSION_STATUS_WAITING,
                                   player[player_id].name);
      break;

    case MSG_LIST_TABLES_FREE: /* 13 */
      list_table(player[player_id].sockfd, 2);
      break;

    case MSG_CHECK_OPEN: /* 14 */
      if (!sync_player_money_from_db(player[player_id].name, player_id)) {
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", "查無此人");
        send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
        break;
      }
      update_client_money(player_id);
      if (player[player_id].money <= MIN_JOIN_MONEY) {
        snprintf(msg_buf, sizeof(msg_buf),
                 "您的賭幣（%ld）不足，必須超過 %d 元才能開桌",
                 player[player_id].money, MIN_JOIN_MONEY);
        payload = cJSON_CreateObject();
        cJSON_AddStringToObject(payload, "text", msg_buf);
        send_json(player[player_id].sockfd, MSG_TEXT_MESSAGE, payload);
        break;
      }
      send_json(player[player_id].sockfd, MSG_OPEN_OK, NULL);
      break;

    case MSG_GAME_START_REQ: /* 15 */ {
      char match_id[64];
      unsigned int ts = (unsigned int)time(NULL);
      /* 反轉時間戳記位元組序：[0][1][2][3] -> [3][2][1][0] */
      unsigned int rev_ts =
          ((ts & 0x000000FFU) << 24) | ((ts & 0x0000FF00U) << 8) |
          ((ts & 0x00FF0000U) >> 8) | ((ts & 0xFF000000U) >> 24);
      unsigned int salt = (unsigned int)(rand() & 0xFFFF);

      snprintf(match_id, sizeof(match_id), "%08X%04X", rev_ts,
               (unsigned int)(((unsigned int)player_id ^ salt) & 0xFFFFU));

      payload = cJSON_CreateObject();
      cJSON_AddStringToObject(payload, "match_id", match_id);
      send_json(player[player_id].sockfd, MSG_GAME_START_REQ, payload);

      /* 將桌長及所有已加入此桌的玩家工作階段狀態更新為 PLAYING */
      update_player_session_status(player_id, SESSION_STATUS_PLAYING,
                                   player[player_id].name);
      for (i = 1; i < MAX_PLAYER; i++) {
        if (player[i].login == 2 && player[i].join == player_id) {
          update_player_session_status(i, SESSION_STATUS_PLAYING,
                                       player[player_id].name);
        }
      }
      break;
    }

    case MSG_WIN_GAME: /* 20 */ {
      struct player_record rec;
      /* 僅允許目前擔任桌長 (serv > 0) 的玩家回報勝負結算 */
      if (player[player_id].serv <= 0) {
        LOG_WARN(
            "MSG_WIN_GAME denied: player [%s](%d) is not a table host "
            "(serv=%d)",
            player[player_id].name, player_id, player[player_id].serv);
        break;
      }
      int winner_id = j_int(data, "winner_id");
      if (winner_id < 0 ||
          !user_repo_find_by_id((unsigned int)winner_id, &rec)) {
        LOG_WARN("MSG_WIN_GAME denied: winner_id %d not found (reported by %s)",
                 winner_id, player[player_id].name);
        break;
      }
      rec.money = (long)j_double(data, "money");
      rec.game_count++;
      if (!user_repo_save(&rec)) {
        LOG_ERROR("MSG_WIN_GAME: failed to save record for winner_id=%d",
                  winner_id);
      }

      LOG_INFO("Game End: Winner [%d] Money update: %ld", winner_id, rec.money);

      for (i = 1; i < MAX_PLAYER; i++) {
        if (player[i].login == 2 && player[i].id == (unsigned int)winner_id) {
          player[i].money = rec.money;
          break;
        }
      }
      break;
    }

    case MSG_FIND_USER: /* 21 */
      find_user(player[player_id].sockfd, j_str(data, "name"));
      break;

    case MSG_GAME_RECORD: /* 900 */ {
      if (data != NULL) {
        char* json_str = cJSON_PrintUnformatted(data);
        if (json_str != NULL) {
          log_game_record(json_str);
          free(json_str);
        }
      }
      break;
    }

    case MSG_LOG_TRACE: /* 901: AI 軌跡日誌 */ {
      if (data != NULL) {
        char* json_str = cJSON_PrintUnformatted(data);
        if (json_str != NULL) {
          bson_t* doc =
              bson_new_from_json((const uint8_t*)json_str, -1, NULL);
          if (doc != NULL) {
            mongo_insert_document(MONGO_DB_NAME, MONGO_COLLECTION_LOGS, doc);
            bson_destroy(doc);
          }
          free(json_str);
        }
      }
      break;
    }

    case MSG_LEAVE: /* 200 */
      close_id(player_id);
      break;

    case MSG_STATUS: /* 201 */
      show_current_state(player_id);
      break;

    case MSG_KICK_USER: /* 202 */ {
      if (strcmp(player[player_id].name, ADMIN_USER) != 0) {
        break;
      }
      const char* target = j_str(data, "name");
      int target_id = find_user_name(target);
      if (target_id > 0 && target_id < MAX_PLAYER && player[target_id].login) {
        LOG_WARN("ADMIN ACTION: [%s] kicked user [%s]", ADMIN_USER, target);
        send_json(player[target_id].sockfd, MSG_LEAVE, NULL);
        close_id(target_id);
      }
      break;
    }

    case MSG_LEAVE_TABLE_GPS: /* 205 */
      if (player[player_id].serv) {
        for (i = 1; i < MAX_PLAYER; i++) {
          if (player[i].join == player_id) {
            player[i].join = 0;
            update_player_session_status(i, SESSION_STATUS_LOBBY, NULL);
          }
        }
        player[player_id].serv = 0;
        player[player_id].join = 0;
        update_player_session_status(player_id, SESSION_STATUS_LOBBY, NULL);
      } else if (player[player_id].join > 0 &&
                 player[player_id].join < MAX_PLAYER) {
        if (player[player[player_id].join].serv > 0) {
          player[player[player_id].join].serv--;
        }
        player[player_id].join = 0;
        update_player_session_status(player_id, SESSION_STATUS_LOBBY, NULL);
      }
      break;

    case MSG_SHUTDOWN: /* 500 */
      if (strcmp(player[player_id].name, ADMIN_USER) == 0) {
        LOG_WARN("ADMIN ACTION: [%s] initiated shutdown", ADMIN_USER);
        shutdown_server();
      }
      break;

    default:
      LOG_ERROR("### cmd=%d player_id=%d sockfd=%d ###", msg_id, player_id,
                player[player_id].sockfd);
      close_connection(player_id);
      LOG_ERROR("Connection to %s error, closed it",
                lookup(&(player[player_id].addr)));
      break;
  }

  /* 已登入玩家執行驗證後指令時，每 30 秒最多更新一次工作階段心跳 */
  if (player[player_id].login == 2 && !is_pre_auth_command(msg_id)) {
    time_t now = time(NULL);
    if (player[player_id].last_heartbeat == 0 ||
        (now - player[player_id].last_heartbeat) >=
            SESSION_HEARTBEAT_INTERVAL_SEC) {
      if (!session_heartbeat(player[player_id].name)) {
        LOG_WARN("Failed to update session heartbeat for %s",
                 player[player_id].name);
      }
      player[player_id].last_heartbeat = now;
    }
  }
}

/*
 * 主伺服器事件迴圈（使用 POSIX poll 取代 select，避免 FD_SETSIZE 溢位）
 */
void gps_processing(void) {
  struct pollfd pfds[MAX_PLAYER];
  int pfd_player_ids[MAX_PLAYER];

  for (;;) {
    nfds_t poll_count = 0;

    pfds[poll_count].fd = gps_sockfd;
    pfds[poll_count].events = POLLIN;
    pfds[poll_count].revents = 0;
    pfd_player_ids[poll_count] = 0;
    poll_count++;

    for (int player_id = 1; player_id < MAX_PLAYER; player_id++) {
      if (player[player_id].login && player[player_id].sockfd >= 0) {
        pfds[poll_count].fd = player[player_id].sockfd;
        pfds[poll_count].events = POLLIN;
        pfds[poll_count].revents = 0;
        pfd_player_ids[poll_count] = player_id;
        poll_count++;
      }
    }

    int ready = poll(pfds, poll_count, -1);
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      LOG_ERROR("poll failed: %d %s", errno, strerror(errno));
      continue;
    }

    /* 處理新連線事件 */
    if (pfds[0].revents & POLLIN) {
      handle_new_connection();
    }

    /* 處理所有就緒客戶端事件 */
    for (nfds_t idx = 1; idx < poll_count; idx++) {
      if (pfds[idx].revents == 0) {
        continue;
      }
      int player_id = pfd_player_ids[idx];
      /* 避免對本輪稍早已被踢除或關閉的連線重複操作 */
      if (!player[player_id].login || player[player_id].sockfd != pfds[idx].fd) {
        continue;
      }
      if (pfds[idx].revents & (POLLERR | POLLNVAL)) {
        LOG_WARN("Socket error on player_id=%d (revents=0x%x), closing",
                 player_id, pfds[idx].revents);
        close_id(player_id);
        continue;
      }
      if (pfds[idx].revents & (POLLIN | POLLHUP)) {
        int msg_id = 0;
        cJSON* data = NULL;
        if (!recv_json(player[player_id].sockfd, &msg_id, &data)) {
          LOG_WARN("cant read code or conn closed!");
          close_id(player_id);
        } else {
          handle_player_message(player_id, msg_id, data);
        }
        if (data != NULL) {
          cJSON_Delete(data);
        }
      }
    }
  }
}

/* SIGSEGV 訊號處理函式：僅使用非同步訊號安全操作 */
void core_dump(int signo) {
  static const char kMsg[] = "FATAL: Received SIGSEGV (core dump)\n";
  ssize_t ignored = write(STDERR_FILENO, kMsg, sizeof(kMsg) - 1);
  (void)ignored;
  signal(signo, SIG_DFL);
  raise(signo);
  _exit(128 + signo);
}

/* SIGBUS 訊號處理函式：僅使用非同步訊號安全操作 */
void bus_err(int signo) {
  static const char kMsg[] = "FATAL: Received SIGBUS (bus error)\n";
  ssize_t ignored = write(STDERR_FILENO, kMsg, sizeof(kMsg) - 1);
  (void)ignored;
  signal(signo, SIG_DFL);
  raise(signo);
  _exit(128 + signo);
}

/* SIGALRM 訊號處理函式：僅設定 sig_atomic_t 旗標 */
void time_out(int signo) {
  (void)signo;
  timeup = 1;
}

/* 從 /dev/urandom 取得隨機位元組，失敗時退回時間/PID/rand 混合來源 */
static void fill_random_bytes(unsigned char* out, size_t len) {
  size_t filled = 0;
  int fd = open("/dev/urandom", O_RDONLY);
  if (fd >= 0) {
    while (filled < len) {
      ssize_t n = read(fd, out + filled, len - filled);
      if (n > 0) {
        filled += (size_t)n;
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else {
        break;
      }
    }
    close(fd);
  }
  if (filled < len) {
    unsigned int mix = (unsigned int)time(NULL) ^ (unsigned int)getpid();
    for (size_t i = filled; i < len; i++) {
      mix ^= (unsigned int)rand() + (unsigned int)(i * 2654435761U);
      out[i] = (unsigned char)(mix & 0xFFU);
    }
  }
}

/*
 * 產生密碼雜湊值：優先使用 SHA-512 ($6$<16字元隨機鹽>$)，
 * 若系統 crypt() 不支援 $6$ 則安全退回 2 字元隨機鹽。
 */
char* genpasswd(const char* pw) {
  static const char kSaltChars[] =
      "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  static char pwbuf[128];
  unsigned char raw_bytes[16];
  char salt_chars[17];
  char sha512_salt[24];
  char* hashed = NULL;

  if (pw == NULL || pw[0] == '\0') {
    return "";
  }

  fill_random_bytes(raw_bytes, sizeof(raw_bytes));
  for (size_t i = 0; i < 16; i++) {
    salt_chars[i] = kSaltChars[raw_bytes[i] & 0x3FU];
  }
  salt_chars[16] = '\0';

  snprintf(sha512_salt, sizeof(sha512_salt), "$6$%s$", salt_chars);
  hashed = crypt(pw, sha512_salt);

  /* 若不支援 SHA-512 ($6$)，退回傳統 2 字元隨機鹽 */
  if (hashed == NULL || hashed[0] == '*') {
    char des_salt[3];
    des_salt[0] = salt_chars[0];
    des_salt[1] = salt_chars[1];
    des_salt[2] = '\0';
    hashed = crypt(pw, des_salt);
  }

  if (hashed == NULL || hashed[0] == '*') {
    return "";
  }

  strncpy(pwbuf, hashed, sizeof(pwbuf) - 1);
  pwbuf[sizeof(pwbuf) - 1] = '\0';
  return pwbuf;
}

/* 固定時間字串比對，防止時序攻擊 (Timing Attack) */
static int safe_strcmp(const char* s1, const char* s2) {
  if (s1 == NULL || s2 == NULL) {
    return 0;
  }
  const unsigned char* p1 = (const unsigned char*)s1;
  const unsigned char* p2 = (const unsigned char*)s2;
  unsigned char result = 0;
  while (*p1 && *p2) {
    result |= (unsigned char)(*p1 ^ *p2);
    p1++;
    p2++;
  }
  result |= (unsigned char)(*p1 ^ *p2);
  return result == 0;
}

/*
 * 檢查密碼：直接將明文與資料庫雜湊值交由 crypt() 驗證，
 * 同時相容舊版 13 字元 DES 雜湊與新版 SHA-512 ($6$) 雜湊。
 */
int checkpasswd(const char* passwd, const char* test) {
  char* pw;

  if (passwd == NULL || test == NULL || passwd[0] == '\0') {
    return 0;
  }

  pw = crypt(test, passwd);
  if (pw == NULL || pw[0] == '*') {
    return 0;
  }
  return safe_strcmp(pw, passwd);
}

int main(int argc, char** argv) {
  const char* mongo_uri;

  setlocale(LC_ALL, "");

  /* 初始化亂數種子以確保對局編號鹽值與備援隨機數具備隨機性 */
  srand((unsigned int)time(NULL) ^ (unsigned int)getpid());

  /* 嘗試將檔案描述子上限提升至系統允許最大值 */
  if (getrlimit(RLIMIT_NOFILE, &fd_limit) == 0) {
    fd_limit.rlim_cur = fd_limit.rlim_max;
    setrlimit(RLIMIT_NOFILE, &fd_limit);
  }
  printf("FD_SIZE=%ld\n", sysconf(_SC_OPEN_MAX));

  signal(SIGSEGV, core_dump);
  signal(SIGBUS, bus_err);
  signal(SIGPIPE, SIG_IGN);
  signal(SIGALRM, time_out);

  LOG_INFO("QKMJ MJGPS Server Ver %s (Build: %s) Starting...", MJGPS_VERSION,
           GIT_HASH);
  log_local_ips();

  /* 環境變數設定 (Cloud Native) */
  const char* env_port = getenv("PORT");
  const char* env_mongo = getenv("MONGO_URI");
  const char* env_limit = getenv("LOGIN_LIMIT");

  if (env_port != NULL) {
    gps_port = atoi(env_port);
    LOG_INFO("Using PORT from environment: %d", gps_port);
  } else if (argc >= 2) {
    gps_port = atoi(argv[1]);
    LOG_INFO("Using PORT from argument: %d", gps_port);
  } else {
    gps_port = DEFAULT_GPS_PORT;
    LOG_INFO("Using default PORT: %d", gps_port);
  }
  if (gps_port <= 0 || gps_port > 65535) {
    LOG_WARN("Invalid PORT %d, falling back to default %d", gps_port,
             DEFAULT_GPS_PORT);
    gps_port = DEFAULT_GPS_PORT;
  }

  if (env_limit != NULL) {
    login_limit = atoi(env_limit);
    if (login_limit <= 0) {
      LOG_WARN("Invalid LOGIN_LIMIT '%s' (<= 0), falling back to default %d",
               env_limit, LOGIN_LIMIT);
      login_limit = LOGIN_LIMIT;
    } else if (login_limit > MAX_PLAYER - 1) {
      LOG_WARN("LOGIN_LIMIT %d exceeds MAX_PLAYER - 1 (%d), capping to %d",
               login_limit, MAX_PLAYER - 1, MAX_PLAYER - 1);
      login_limit = MAX_PLAYER - 1;
    } else {
      LOG_INFO("Using LOGIN_LIMIT from environment: %d", login_limit);
    }
  } else {
    login_limit = LOGIN_LIMIT;
  }
  if (login_limit <= 0) {
    login_limit = 1;
  } else if (login_limit > MAX_PLAYER - 1) {
    login_limit = MAX_PLAYER - 1;
  }

  /* 初始化 MongoDB 連線 */
  if (env_mongo != NULL) {
    mongo_uri = env_mongo;
    LOG_INFO("Using MONGO_URI from environment");
  } else {
    mongo_uri = "mongodb://localhost:27017";
    LOG_INFO("Using default MONGO_URI");
  }

  if (!mongo_connect(mongo_uri)) {
    LOG_FATAL("Failed to connect to MongoDB at %s", mongo_uri);
    exit(1);
  }

  init_server_id();
  LOG_INFO("Server instance ID: %s", server_id);
  session_mgmt_init();
  /* 清除同一伺服器識別碼可能殘留的舊工作階段（例如容器異常重啟後重用 PID） */
  session_destroy_by_server(server_id);
  init_socket();
  init_variable();
  gps_processing();

  session_destroy_by_server(server_id);
  session_mgmt_cleanup();
  mongo_disconnect();
  return 0;
}
