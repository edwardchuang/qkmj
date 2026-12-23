#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

/*
 * QKMJ 帳號紀錄管理工具 (mjrec)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mjgps.h"
#include "mjgps_mongo_helpers.h"
#include "mongo.h"
#include "user_repo.h"

/* 清除標準輸入緩衝區直到換行或 EOF */
static void clear_stdin_line(void) {
  int ch;
  while ((ch = getchar()) != '\n' && ch != EOF) {
  }
}

/* 安全格式化時間戳記字串，避免 ctime 回傳 NULL 導致崩潰 */
static void format_timestamp(time_t timestamp, char* buf, size_t buf_size) {
  char tmp[32];
  if (buf == NULL || buf_size == 0) {
    return;
  }
  if (ctime_r(&timestamp, tmp) != NULL) {
    tmp[strcspn(tmp, "\n")] = '\0';
    snprintf(buf, buf_size, "%s", tmp);
  } else {
    snprintf(buf, buf_size, "N/A");
  }
}

/* 查詢並列印符合條件的使用者紀錄 */
static void print_record(void) {
  struct player_record tmprec;
  char time1[40];
  char time2[40];
  int player_num = 0;
  int choice = 0;
  int id = 0;
  char name[40];
  long money = 0;

  bson_t* query = bson_new();

  printf("(1) 以 id 查看特定使用者\n");
  printf("(2) 以名稱查看特定使用者\n");
  printf("(3) 查看所有使用者\n");
  printf("(4) 查看此金額以上的使用者\n");
  printf("(5) 查看此金額以下的使用者\n");
  printf("\n請輸入你的選擇:");
  if (scanf("%d", &choice) != 1) {
    clear_stdin_line();
    printf("輸入格式錯誤。\n");
    bson_destroy(query);
    return;
  }

  switch (choice) {
    case 1:
      printf("請輸入你要查看的 id:");
      if (scanf("%d", &id) != 1 || id < 0) {
        clear_stdin_line();
        bson_destroy(query);
        return;
      }
      BSON_APPEND_INT64(query, "user_id", (int64_t)id);
      break;

    case 2:
      printf("請輸入你要查看的名稱:");
      clear_stdin_line();
      if (fgets(name, sizeof(name), stdin) == NULL) {
        bson_destroy(query);
        return;
      }
      name[strcspn(name, "\n")] = '\0';
      BSON_APPEND_UTF8(query, "name", name);
      break;

    case 3:
      /* 空查詢條件代表列出所有使用者 */
      break;

    case 4:
      printf("請輸入金額:");
      if (scanf("%ld", &money) != 1) {
        clear_stdin_line();
        bson_destroy(query);
        return;
      }
      bson_destroy(query);
      query = BCON_NEW("money", "{", "$gte", BCON_INT64((int64_t)money), "}");
      break;

    case 5:
      printf("請輸入金額:");
      if (scanf("%ld", &money) != 1) {
        clear_stdin_line();
        bson_destroy(query);
        return;
      }
      bson_destroy(query);
      query = BCON_NEW("money", "{", "$lte", BCON_INT64((int64_t)money), "}");
      break;

    default:
      bson_destroy(query);
      return;
  }

  mongoc_cursor_t* cursor = user_repo_find_cursor(query);
  const bson_t* doc = NULL;

  if (cursor != NULL) {
    while (mongoc_cursor_next(cursor, &doc)) {
      bson_to_record(doc, &tmprec);

      printf("%u %10s %15s %ld %d %d %d  %s\n", tmprec.id, tmprec.name,
             tmprec.password, tmprec.money, tmprec.level, tmprec.login_count,
             tmprec.game_count, tmprec.last_login_from);

      format_timestamp(tmprec.regist_time, time1, sizeof(time1));
      format_timestamp(tmprec.last_login_time, time2, sizeof(time2));
      printf("              %s    %s\n", time1, time2);

      if (tmprec.name[0] != '\0') {
        player_num++;
      }
    }
    mongoc_cursor_destroy(cursor);
  }

  printf("--------------------------------------------------------------\n");
  if (choice == 3) {
    printf("共 %d 人註冊\n", player_num);
  }

  bson_destroy(query);
}

/* 修改指定使用者資料 */
static void modify_user(void) {
  struct player_record rec;
  int choice = 0;
  char name[40];
  char account[40];
  long money = 0;

  printf("請輸入使用者帳號:");
  clear_stdin_line();
  if (fgets(account, sizeof(account), stdin) == NULL) {
    return;
  }
  account[strcspn(account, "\n")] = '\0';

  if (!user_repo_find_by_name(account, &rec)) {
    printf("查無此人\n");
    return;
  }

  printf("\n");
  printf("(1) 更改名稱\n");
  printf("(2) 重設密碼\n");
  printf("(3) 更改金額\n");
  printf("(4) 取消更改\n");
  printf("\n請輸入你的選擇:");
  if (scanf("%d", &choice) != 1) {
    clear_stdin_line();
    printf("輸入格式錯誤。\n");
    return;
  }
  printf("\n");

  switch (choice) {
    case 1:
      printf("請輸入要更改的名稱:");
      clear_stdin_line();
      if (fgets(name, sizeof(name), stdin) == NULL) {
        return;
      }
      name[strcspn(name, "\n")] = '\0';
      strncpy(rec.name, name, sizeof(rec.name) - 1);
      rec.name[sizeof(rec.name) - 1] = '\0';
      printf("改名為 %s\n", rec.name);
      break;

    case 2:
      rec.password[0] = '\0';
      printf("密碼已重設!\n");
      break;

    case 3:
      printf("請輸入要更改的金額:");
      if (scanf("%ld", &money) != 1) {
        clear_stdin_line();
        printf("輸入格式錯誤。\n");
        return;
      }
      rec.money = money;
      printf("金額更改為 %ld\n", money);
      break;

    default:
      return;
  }

  if (!user_repo_save(&rec)) {
    fprintf(stderr, "儲存使用者資料失敗。\n");
  }
}

int main(void) {
  int choice = 0;
  int id = 0;
  const char* mongo_uri = getenv("MONGO_URI");

  if (mongo_uri == NULL) {
    mongo_uri = "mongodb://localhost:27017";
  }
  if (!mongo_connect(mongo_uri)) {
    fprintf(stderr, "無法連線至 MongoDB：%s\n", mongo_uri);
    return 1;
  }

  while (1) {
    printf("\n");
    printf("(1) 列出所有使用者資料\n");
    printf("(2) 刪除使用者\n");
    printf("(3) 更改使用者資料\n");
    printf("(4) 離開\n\n");
    printf("請輸入你的選擇:");
    if (scanf("%d", &choice) != 1) {
      if (feof(stdin)) {
        break;
      }
      clear_stdin_line();
      printf("輸入格式錯誤，請重新輸入。\n");
      continue;
    }

    switch (choice) {
      case 1:
        print_record();
        break;

      case 2:
        printf("請輸入使用者代號:");
        if (scanf("%d", &id) != 1) {
          clear_stdin_line();
          printf("輸入格式錯誤。\n");
          break;
        }
        if (id >= 0) {
          if (user_repo_delete((unsigned int)id)) {
            printf("已刪除使用者 %d。\n", id);
          } else {
            fprintf(stderr, "刪除使用者 %d 失敗。\n", id);
          }
        }
        break;

      case 3:
        modify_user();
        break;

      default:
        mongo_disconnect();
        return 0;
    }
  }

  mongo_disconnect();
  return 0;
}
