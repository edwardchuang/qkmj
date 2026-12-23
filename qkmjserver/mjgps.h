#ifndef QKMJSERVER_MJGPS_H_
#define QKMJSERVER_MJGPS_H_

#include <netinet/in.h>
#include <time.h>

#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif

#define DEFAULT_GPS_PORT 7001
#define DEFAULT_GPS_IP "0.0.0.0"
#define MAX_PLAYER 500
#define LOGIN_LIMIT 200
#define ASK_MODE 1
#define CMD_MODE 2
#define DEFAULT_MONEY 40000

/* 儲存於資料庫的玩家帳號紀錄 */
struct player_record {
  unsigned int id;
  char name[20];
  char password[128];
  long money;
  int level;
  int login_count;
  int game_count;
  time_t regist_time;
  time_t last_login_time;
  char last_login_from[60];
};

/* 線上連線玩家的即時狀態資訊 */
struct player_info {
  int sockfd;
  int login;
  unsigned int id;
  char name[20];
  char username[30];
  long money;
  int serv;
  int join;
  int type;
  char note[80];
  int input_mode;
  int prev_request;
  struct sockaddr_in addr;
  int port;
  char version[10];
  int is_ai;
};

const char* lookup(struct sockaddr_in* cli_addrp);
char* genpasswd(const char* pw);
int checkpasswd(const char* passwd, const char* test);

int check_user(int player_id);
void write_record(void);
void close_id(int player_id);
void close_connection(int player_id);
void shutdown_server(void);

/* 伺服器功能函式原型 */
void display_msg(int player_id, const char* msg);
void list_player(int fd);
void list_table(int fd, int mode);
void list_stat(int fd, const char* name);
void who(int fd, const char* name);
void lurker(int fd);
void find_user(int fd, const char* name);
void broadcast(int player_id, const char* msg);
void send_msg(int player_id, char* msg);
void invite(int player_id, const char* name);
void init_socket(void);
void init_variable(void);
int read_user_name(const char* name);
int read_user_name_update(const char* name, int player_id);
int read_user_id(unsigned int id);
int add_user(int player_id, const char* name, const char* passwd);
void print_news(int fd);
void welcome_user(int player_id);
void show_online_users(int player_id);
void show_current_state(int player_id);
void update_client_money(int player_id);
int find_user_name(const char* name);
void gps_processing(void);
void core_dump(int signo);
void bus_err(int signo);
void time_out(int signo);

#endif  /* QKMJSERVER_MJGPS_H_ */
