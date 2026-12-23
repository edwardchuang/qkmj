#if !defined(_POSIX_C_SOURCE) || _POSIX_C_SOURCE < 200809L
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "protocol.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* 單一 JSON 封包的最大緩衝區大小（含結尾 '\0'） */
#define MAX_JSON_PACKET_SIZE 65536
/* 每次 MSG_PEEK 預讀的區塊大小 */
#define PEEK_SIZE 4096
/* 傳送單一封包的總逾時上限（毫秒） */
#define SEND_TIMEOUT_MS 2000
/* 接收單一封包的總逾時上限（毫秒） */
#define RECV_TIMEOUT_MS 5000

/*
 * 取得單調遞增時鐘（CLOCK_MONOTONIC）的目前時間（毫秒）。
 * 失敗時回傳 -1。
 */
static int64_t get_monotonic_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return -1;
  }
  return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

/*
 * 計算距離截止時間尚餘的毫秒數；已逾時回傳 0。
 * 若時鐘初始化失敗（deadline_ms < 0），回傳 fallback_ms。
 */
static int remaining_ms(int64_t deadline_ms, int fallback_ms) {
  if (deadline_ms < 0) {
    return fallback_ms;
  }
  int64_t now_ms = get_monotonic_ms();
  if (now_ms < 0 || now_ms >= deadline_ms) {
    return 0;
  }
  int64_t diff = deadline_ms - now_ms;
  if (diff > INT_MAX) {
    return INT_MAX;
  }
  return (int)diff;
}

/*
 * 使用 POSIX poll() 等待檔案描述子就緒，直到達到整體截止時間。
 * 回傳值：1 表示就緒，0 表示逾時，-1 表示錯誤或無效 fd。
 */
static int wait_fd_ready(int fd, short events, int64_t deadline_ms,
                         int fallback_ms) {
  for (;;) {
    int timeout_ms = remaining_ms(deadline_ms, fallback_ms);
    if (timeout_ms <= 0) {
      return 0;
    }

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, timeout_ms);
    if (ret < 0) {
      if (errno == EINTR) {
        continue;
      }
      return -1;
    }
    if (ret == 0) {
      return 0;
    }

    if ((pfd.revents & POLLNVAL) != 0) {
      return -1;
    }
    if ((events & POLLOUT) != 0) {
      if ((pfd.revents & (POLLERR | POLLHUP)) != 0) {
        return -1;
      }
      return ((pfd.revents & POLLOUT) != 0) ? 1 : -1;
    }

    /* 讀取時若同時有 POLLIN 與 POLLHUP，允許後續 recv/read 讀完緩衝區殘餘資料 */
    if ((pfd.revents & POLLERR) != 0 && (pfd.revents & POLLIN) == 0) {
      return -1;
    }
    if ((pfd.revents & (POLLIN | POLLHUP)) != 0) {
      return 1;
    }
    return -1;
  }
}

/*
 * 在截止時間內將 buf 中的 total_len 位元組（含結尾 '\0'）完整寫入 fd。
 * 正確處理 EINTR、EAGAIN、EWOULDBLOCK 與部分寫入。
 * 成功回傳 1，逾時或失敗回傳 0。
 */
static int send_all_until(int fd, const char* buf, size_t total_len,
                          int64_t deadline_ms) {
  size_t written = 0;
  while (written < total_len) {
    int ready = wait_fd_ready(fd, POLLOUT, deadline_ms, SEND_TIMEOUT_MS);
    if (ready <= 0) {
      fprintf(stderr, "Error: send_json write timeout or error on fd %d\n", fd);
      return 0;
    }

    ssize_t write_count = write(fd, buf + written, total_len - written);
    if (write_count < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
        continue;
      }
      return 0;
    }
    if (write_count == 0) {
      return 0;
    }
    written += (size_t)write_count;
  }
  return 1;
}

/*
 * 在截止時間內從 fd 精確讀取 len 位元組至 dst。
 * 正確處理 EINTR、部分讀取、EOF 與非阻塞 EAGAIN/EWOULDBLOCK。
 * 成功回傳 1，逾時、EOF 或失敗回傳 0。
 */
static int read_exact_until(int fd, char* dst, size_t len,
                            int64_t deadline_ms) {
  size_t total_read = 0;
  while (total_read < len) {
    ssize_t read_count = read(fd, dst + total_read, len - total_read);
    if (read_count < 0) {
      if (errno == EINTR) {
        if (remaining_ms(deadline_ms, RECV_TIMEOUT_MS) <= 0) {
          return 0;
        }
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        if (wait_fd_ready(fd, POLLIN, deadline_ms, RECV_TIMEOUT_MS) <= 0) {
          return 0;
        }
        continue;
      }
      return 0;
    }
    if (read_count == 0) {
      /* 對端已關閉連線（EOF） */
      return 0;
    }
    total_read += (size_t)read_count;
  }
  return 1;
}

/*
 * 在整體截止時間內自 fd 接收一個以 '\0' 結尾的完整封包至 buf。
 * 成功回傳 1（確保 buf 為非空且以 '\0' 結尾之字串），失敗回傳 0。
 */
static int recv_packet_until(int fd, char* buf, size_t buf_size,
                             int64_t deadline_ms) {
  char peek_buf[PEEK_SIZE];
  size_t received = 0;
  int got_terminator = 0;

  while (received < buf_size) {
    int ready = wait_fd_ready(fd, POLLIN, deadline_ms, RECV_TIMEOUT_MS);
    if (ready <= 0) {
      return 0;
    }

    /* 預讀資料以尋找 '\0' 邊界，避免多讀到下一個封包的位元組 */
    ssize_t peek_count = recv(fd, peek_buf, sizeof(peek_buf), MSG_PEEK);
    if (peek_count < 0) {
      if (errno == EINTR) {
        if (remaining_ms(deadline_ms, RECV_TIMEOUT_MS) <= 0) {
          return 0;
        }
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        continue;
      }
      return 0;
    }
    if (peek_count == 0) {
      /* 對端已關閉連線 */
      return 0;
    }

    const char* null_pos =
        (const char*)memchr(peek_buf, '\0', (size_t)peek_count);
    if (null_pos != NULL) {
      size_t chunk_len = (size_t)(null_pos - peek_buf) + 1;
      if (received + chunk_len > buf_size) {
        return 0;
      }
      if (!read_exact_until(fd, &buf[received], chunk_len, deadline_ms)) {
        return 0;
      }
      received += chunk_len;
      got_terminator = 1;
      break;
    }

    size_t chunk_len = (size_t)peek_count;
    /* 尚未讀到 '\0'，必須保留至少 1 位元組空間給終止符號 */
    if (received + chunk_len >= buf_size) {
      return 0;
    }
    if (!read_exact_until(fd, &buf[received], chunk_len, deadline_ms)) {
      return 0;
    }
    received += chunk_len;
  }

  if (!got_terminator || received <= 1 || buf[received - 1] != '\0' ||
      buf[0] == '\0') {
    return 0;
  }
  return 1;
}

int send_json(int fd, int msg_id, cJSON* data) {
  if (fd < 0) {
    if (data != NULL) {
      cJSON_Delete(data);
    }
    return 0;
  }

  cJSON* root = cJSON_CreateObject();
  if (root == NULL) {
    if (data != NULL) {
      cJSON_Delete(data);
    }
    return 0;
  }

  if (cJSON_AddNumberToObject(root, "id", msg_id) == NULL) {
    if (data != NULL) {
      cJSON_Delete(data);
    }
    cJSON_Delete(root);
    return 0;
  }

  if (data != NULL) {
    if (!cJSON_AddItemToObject(root, "data", data)) {
      cJSON_Delete(data);
      cJSON_Delete(root);
      return 0;
    }
  }

  char* json_str = cJSON_PrintUnformatted(root);
  /* 序列化完成後即可釋放 JSON 樹，無須於網路 I/O 期間保留 */
  cJSON_Delete(root);
  if (json_str == NULL) {
    return 0;
  }

  size_t len = strlen(json_str);
  if (len >= MAX_JSON_PACKET_SIZE) {
    fprintf(stderr, "Error: JSON packet too large (%zu bytes, max %d)\n", len,
            MAX_JSON_PACKET_SIZE - 1);
    free(json_str);
    return 0;
  }

  /* 將 JSON 字串與結尾的 '\0' 終止位元組一併送出，避免非阻塞寫入遺失結尾符號 */
  size_t total_len = len + 1;
  int64_t start_ms = get_monotonic_ms();
  int64_t deadline_ms = (start_ms >= 0) ? (start_ms + SEND_TIMEOUT_MS) : -1;
  int ok = send_all_until(fd, json_str, total_len, deadline_ms);
  free(json_str);
  return ok;
}

int recv_json(int fd, int* msg_id, cJSON** data) {
  if (data != NULL) {
    *data = NULL;
  }
  if (msg_id != NULL) {
    *msg_id = 0;
  }
  if (fd < 0 || msg_id == NULL || data == NULL) {
    return 0;
  }

  char buf[MAX_JSON_PACKET_SIZE];
  int64_t start_ms = get_monotonic_ms();
  int64_t deadline_ms = (start_ms >= 0) ? (start_ms + RECV_TIMEOUT_MS) : -1;

  if (!recv_packet_until(fd, buf, sizeof(buf), deadline_ms)) {
    return 0;
  }

  cJSON* root = cJSON_Parse(buf);
  if (root == NULL) {
    return 0;
  }
  if (!cJSON_IsObject(root)) {
    cJSON_Delete(root);
    return 0;
  }

  cJSON* id_item = cJSON_GetObjectItem(root, "id");
  if (id_item == NULL || !cJSON_IsNumber(id_item)) {
    cJSON_Delete(root);
    return 0;
  }
  *msg_id = id_item->valueint;

  cJSON* data_item = cJSON_GetObjectItem(root, "data");
  if (data_item != NULL) {
    /* 將 data 節點自 root 分離，由呼叫端接管並負責釋放 */
    *data = cJSON_DetachItemViaPointer(root, data_item);
  } else {
    *data = NULL;
  }

  cJSON_Delete(root);
  return 1;
}
