#include <gtest/gtest.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "protocol.h"
#include "protocol_def.h"

namespace {

// 使用智慧指標管理接收到的 cJSON 物件，確保即使斷言提早失敗也不會洩漏記憶體
using CJsonPtr = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

CJsonPtr WrapCJson(cJSON* ptr) {
  return CJsonPtr(ptr, &cJSON_Delete);
}

// 協定層單元測試夾具，為每個測試案例建立獨立的 POSIX socketpair
class ProtocolTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds_), 0);
  }

  void TearDown() override {
    CloseEnd(0);
    CloseEnd(1);
  }

  void CloseEnd(int index) {
    if (fds_[index] >= 0) {
      close(fds_[index]);
      fds_[index] = -1;
    }
  }

  static void SetNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    ASSERT_NE(flags, -1);
    ASSERT_NE(fcntl(fd, F_SETFL, flags | O_NONBLOCK), -1);
  }

  // 將指定長度的原始位元組完整寫入檔案描述子，正確處理 EINTR
  static bool WriteAll(int fd, const void* buf, size_t len) {
    const char* ptr = static_cast<const char*>(buf);
    size_t written = 0;
    while (written < len) {
      ssize_t n = write(fd, ptr + written, len - written);
      if (n < 0) {
        if (errno == EINTR) {
          continue;
        }
        return false;
      }
      if (n == 0) {
        return false;
      }
      written += static_cast<size_t>(n);
    }
    return true;
  }

  // 檢查指定 socket 目前是否沒有殘留可讀取位元組
  static bool HasPendingReadableData(int fd) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int ret = poll(&pfd, 1, 0);
    return ret > 0 && (pfd.revents & POLLIN) != 0;
  }

  int fds_[2] = {-1, -1};
};

// 1. 測試帶有巢狀 JSON 資料的完整往返傳輸（含 UTF-8 繁體中文字串與陣列）
TEST_F(ProtocolTest, RoundTripWithPayload) {
  cJSON* payload = cJSON_CreateObject();
  ASSERT_NE(payload, nullptr);
  ASSERT_NE(cJSON_AddStringToObject(payload, "name", "玩家測試"), nullptr);
  ASSERT_NE(cJSON_AddNumberToObject(payload, "version", 2026), nullptr);
  ASSERT_NE(cJSON_AddBoolToObject(payload, "reconnect", 1), nullptr);

  cJSON* meta = cJSON_AddObjectToObject(payload, "meta");
  ASSERT_NE(meta, nullptr);
  ASSERT_NE(cJSON_AddStringToObject(meta, "host", "127.0.0.1"), nullptr);
  ASSERT_NE(cJSON_AddNumberToObject(meta, "port", 7001), nullptr);

  cJSON* seats = cJSON_AddArrayToObject(payload, "seats");
  ASSERT_NE(seats, nullptr);
  for (int seat = 1; seat <= 4; ++seat) {
    ASSERT_TRUE(cJSON_AddItemToArray(seats, cJSON_CreateNumber(seat)));
  }

  // send_json 會接管 payload 的所有權並負責釋放
  ASSERT_EQ(send_json(fds_[0], MSG_LOGIN, payload), 1);

  int msg_id = -1;
  cJSON* raw_data = nullptr;
  ASSERT_EQ(recv_json(fds_[1], &msg_id, &raw_data), 1);
  CJsonPtr received = WrapCJson(raw_data);

  EXPECT_EQ(msg_id, MSG_LOGIN);
  ASSERT_NE(received.get(), nullptr);
  ASSERT_TRUE(cJSON_IsObject(received.get()));

  EXPECT_STREQ(
      cJSON_GetStringValue(cJSON_GetObjectItem(received.get(), "name")),
      "玩家測試");
  cJSON* version_item = cJSON_GetObjectItem(received.get(), "version");
  ASSERT_TRUE(cJSON_IsNumber(version_item));
  EXPECT_EQ(version_item->valueint, 2026);
  EXPECT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(received.get(), "reconnect")));

  cJSON* recv_meta = cJSON_GetObjectItem(received.get(), "meta");
  ASSERT_TRUE(cJSON_IsObject(recv_meta));
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(recv_meta, "host")),
               "127.0.0.1");
  cJSON* port_item = cJSON_GetObjectItem(recv_meta, "port");
  ASSERT_TRUE(cJSON_IsNumber(port_item));
  EXPECT_EQ(port_item->valueint, 7001);

  cJSON* recv_seats = cJSON_GetObjectItem(received.get(), "seats");
  ASSERT_TRUE(cJSON_IsArray(recv_seats));
  ASSERT_EQ(cJSON_GetArraySize(recv_seats), 4);
  for (int i = 0; i < 4; ++i) {
    cJSON* item = cJSON_GetArrayItem(recv_seats, i);
    ASSERT_TRUE(cJSON_IsNumber(item));
    EXPECT_EQ(item->valueint, i + 1);
  }
  EXPECT_FALSE(HasPendingReadableData(fds_[1]));
}

// 2. 測試不帶附加資料（data == NULL）的封包往返傳輸
TEST_F(ProtocolTest, RoundTripNullPayload) {
  ASSERT_EQ(send_json(fds_[0], MSG_WELCOME, nullptr), 1);

  int msg_id = -1;
  cJSON* raw_data = nullptr;
  ASSERT_EQ(recv_json(fds_[1], &msg_id, &raw_data), 1);
  CJsonPtr received = WrapCJson(raw_data);

  EXPECT_EQ(msg_id, MSG_WELCOME);
  EXPECT_EQ(received.get(), nullptr);
  EXPECT_FALSE(HasPendingReadableData(fds_[1]));
}

// 3. 測試連續管線化傳送 3 個封包後，recv_json 可依序精確切分且不超讀下一封包
TEST_F(ProtocolTest, PipelinedMultipleFrames) {
  cJSON* frame1 = cJSON_CreateObject();
  ASSERT_NE(frame1, nullptr);
  ASSERT_NE(cJSON_AddStringToObject(frame1, "user", "Alice"), nullptr);
  ASSERT_NE(cJSON_AddNumberToObject(frame1, "seq", 1), nullptr);

  cJSON* frame3 = cJSON_CreateObject();
  ASSERT_NE(frame3, nullptr);
  ASSERT_NE(cJSON_AddNumberToObject(frame3, "card", 23), nullptr);
  ASSERT_NE(cJSON_AddNumberToObject(frame3, "seq", 3), nullptr);

  ASSERT_EQ(send_json(fds_[0], MSG_LOGIN, frame1), 1);
  ASSERT_EQ(send_json(fds_[0], MSG_WELCOME, nullptr), 1);
  ASSERT_EQ(send_json(fds_[0], MSG_THROW_CARD, frame3), 1);

  // 讀取第 1 個封包
  int msg_id = -1;
  cJSON* raw1 = nullptr;
  ASSERT_EQ(recv_json(fds_[1], &msg_id, &raw1), 1);
  CJsonPtr recv1 = WrapCJson(raw1);
  EXPECT_EQ(msg_id, MSG_LOGIN);
  ASSERT_NE(recv1.get(), nullptr);
  EXPECT_STREQ(cJSON_GetStringValue(cJSON_GetObjectItem(recv1.get(), "user")),
               "Alice");
  cJSON* seq1 = cJSON_GetObjectItem(recv1.get(), "seq");
  ASSERT_TRUE(cJSON_IsNumber(seq1));
  EXPECT_EQ(seq1->valueint, 1);

  // 讀取第 2 個封包（無 payload）
  msg_id = -1;
  cJSON* raw2 = nullptr;
  ASSERT_EQ(recv_json(fds_[1], &msg_id, &raw2), 1);
  CJsonPtr recv2 = WrapCJson(raw2);
  EXPECT_EQ(msg_id, MSG_WELCOME);
  EXPECT_EQ(recv2.get(), nullptr);

  // 讀取第 3 個封包
  msg_id = -1;
  cJSON* raw3 = nullptr;
  ASSERT_EQ(recv_json(fds_[1], &msg_id, &raw3), 1);
  CJsonPtr recv3 = WrapCJson(raw3);
  EXPECT_EQ(msg_id, MSG_THROW_CARD);
  ASSERT_NE(recv3.get(), nullptr);
  cJSON* card3 = cJSON_GetObjectItem(recv3.get(), "card");
  ASSERT_TRUE(cJSON_IsNumber(card3));
  EXPECT_EQ(card3->valueint, 23);
  cJSON* seq3 = cJSON_GetObjectItem(recv3.get(), "seq");
  ASSERT_TRUE(cJSON_IsNumber(seq3));
  EXPECT_EQ(seq3->valueint, 3);

  EXPECT_FALSE(HasPendingReadableData(fds_[1]));
}

// 4. 測試雙端非阻塞（O_NONBLOCK）下約 50KB 大封包的部分讀寫、poll 與結尾 '\0' 完整性
TEST_F(ProtocolTest, LargeNonBlockingPayload) {
  SetNonBlocking(fds_[0]);
  SetNonBlocking(fds_[1]);

  // 盡力縮小核心緩衝區以確保 50KB 寫入觸發 EAGAIN 與 poll(POLLOUT)
  int small_buf = 8192;
  (void)setsockopt(fds_[0], SOL_SOCKET, SO_SNDBUF, &small_buf,
                   sizeof(small_buf));
  (void)setsockopt(fds_[1], SOL_SOCKET, SO_RCVBUF, &small_buf,
                   sizeof(small_buf));

  constexpr size_t kLargeLen = 50000;
  std::string large_text(kLargeLen, 'A');
  for (size_t i = 0; i < kLargeLen; ++i) {
    large_text[i] = static_cast<char>('A' + (i % 26));
  }

  cJSON* payload = cJSON_CreateObject();
  ASSERT_NE(payload, nullptr);
  ASSERT_NE(cJSON_AddStringToObject(payload, "blob", large_text.c_str()),
            nullptr);
  ASSERT_NE(cJSON_AddNumberToObject(payload, "seq", 42), nullptr);

  int send_large_ok = 0;
  int send_tail_ok = 0;
  std::thread sender([&]() {
    send_large_ok = send_json(fds_[0], MSG_LOG_TRACE, payload);
    if (send_large_ok == 1) {
      // 緊接著送出尾端小封包，驗證大封包結尾 '\0' 邊界未偏移
      send_tail_ok = send_json(fds_[0], MSG_WELCOME, nullptr);
    }
  });

  int msg_id = -1;
  cJSON* raw_large = nullptr;
  int recv_large_ok = recv_json(fds_[1], &msg_id, &raw_large);
  CJsonPtr recv_large = WrapCJson(raw_large);

  int tail_id = -1;
  cJSON* raw_tail = nullptr;
  int recv_tail_ok = 0;
  if (recv_large_ok == 1) {
    recv_tail_ok = recv_json(fds_[1], &tail_id, &raw_tail);
  }
  CJsonPtr recv_tail = WrapCJson(raw_tail);

  // 無論結果如何皆先回收背景執行緒，避免斷言失敗造成未 join 崩潰
  sender.join();

  ASSERT_EQ(send_large_ok, 1);
  ASSERT_EQ(recv_large_ok, 1);
  EXPECT_EQ(msg_id, MSG_LOG_TRACE);
  ASSERT_NE(recv_large.get(), nullptr);

  cJSON* blob_item = cJSON_GetObjectItem(recv_large.get(), "blob");
  ASSERT_TRUE(cJSON_IsString(blob_item));
  const char* recv_str = cJSON_GetStringValue(blob_item);
  ASSERT_NE(recv_str, nullptr);
  EXPECT_EQ(std::strlen(recv_str), kLargeLen);
  EXPECT_EQ(std::string(recv_str), large_text);

  cJSON* seq_item = cJSON_GetObjectItem(recv_large.get(), "seq");
  ASSERT_TRUE(cJSON_IsNumber(seq_item));
  EXPECT_EQ(seq_item->valueint, 42);

  ASSERT_EQ(send_tail_ok, 1);
  ASSERT_EQ(recv_tail_ok, 1);
  EXPECT_EQ(tail_id, MSG_WELCOME);
  EXPECT_EQ(recv_tail.get(), nullptr);
  EXPECT_FALSE(HasPendingReadableData(fds_[1]));
}

// 5. 測試拒絕 >= 65536 位元組之超大封包，並確認 send_json 正確釋放 data 無記憶體洩漏
TEST_F(ProtocolTest, RejectsOversizedPacket) {
  // 明顯超出上限的封包（> 65536 位元組）
  std::string huge_str(65536, 'x');
  cJSON* huge_payload = cJSON_CreateObject();
  ASSERT_NE(huge_payload, nullptr);
  ASSERT_NE(cJSON_AddStringToObject(huge_payload, "blob", huge_str.c_str()),
            nullptr);
  EXPECT_EQ(send_json(fds_[0], MSG_LOG_TRACE, huge_payload), 0);

  // 恰好等於 MAX_JSON_PACKET_SIZE (65536) 之邊界封包（含 '\0' 需 65537 位元組）
  // 序列化格式：{"id":901,"data":{"s":"..."}} -> 外框長度為 26 位元組
  constexpr size_t kEnvelopeOverhead = 26;
  std::string boundary_str(65536 - kEnvelopeOverhead, 'y');
  cJSON* boundary_payload = cJSON_CreateObject();
  ASSERT_NE(boundary_payload, nullptr);
  ASSERT_NE(cJSON_AddStringToObject(boundary_payload, "s",
                                    boundary_str.c_str()),
            nullptr);
  EXPECT_EQ(send_json(fds_[0], MSG_LOG_TRACE, boundary_payload), 0);

  // 確認兩個被拒絕的封包皆未向 socket 寫入任何位元組
  EXPECT_FALSE(HasPendingReadableData(fds_[1]));
}

// 6. 測試無效檔案描述子與空輸出指標參數之防禦性處理與所有權釋放
TEST_F(ProtocolTest, InvalidFdAndNullOutputArgs) {
  cJSON* payload = cJSON_CreateObject();
  ASSERT_NE(payload, nullptr);
  ASSERT_NE(cJSON_AddStringToObject(payload, "key", "value"), nullptr);
  // 傳入無效 fd 時 send_json 應回傳 0 且負責釋放 payload（由 ASan/LSan 驗證）
  EXPECT_EQ(send_json(-1, MSG_LOGIN, payload), 0);
  EXPECT_EQ(send_json(-1, MSG_WELCOME, nullptr), 0);

  int msg_id = 777;
  cJSON* data = nullptr;
  EXPECT_EQ(recv_json(-1, &msg_id, &data), 0);
  EXPECT_EQ(msg_id, 0);
  EXPECT_EQ(data, nullptr);

  EXPECT_EQ(recv_json(fds_[1], nullptr, &data), 0);
  EXPECT_EQ(data, nullptr);

  msg_id = 888;
  EXPECT_EQ(recv_json(fds_[1], &msg_id, nullptr), 0);
  EXPECT_EQ(msg_id, 0);

  EXPECT_EQ(recv_json(fds_[1], nullptr, nullptr), 0);
}

// 7. 測試格式損毀的 JSON、缺少 id 欄位或 id 型別錯誤之封包處理
TEST_F(ProtocolTest, MalformedJsonAndMissingId) {
  const std::string bad_frames[] = {
      "not-json",
      "{}",
      "{\"id\":\"bad\"}",
      "{\"id\":\"bad\",\"data\":{\"k\":\"v\"}}",
      "[1,2,3]",
      "",
  };

  for (const std::string& frame : bad_frames) {
    ASSERT_TRUE(WriteAll(fds_[0], frame.c_str(), frame.size() + 1));

    int msg_id = 999;
    cJSON* raw_data = nullptr;
    EXPECT_EQ(recv_json(fds_[1], &msg_id, &raw_data), 0);
    EXPECT_EQ(msg_id, 0);
    EXPECT_EQ(raw_data, nullptr);
    if (raw_data != nullptr) {
      cJSON_Delete(raw_data);
    }
  }

  // 異常封包之後緊接合法封包，確認連線邊界未受破壞
  ASSERT_EQ(send_json(fds_[0], MSG_WELCOME, nullptr), 1);
  int msg_id = -1;
  cJSON* raw_ok = nullptr;
  ASSERT_EQ(recv_json(fds_[1], &msg_id, &raw_ok), 1);
  CJsonPtr ok_data = WrapCJson(raw_ok);
  EXPECT_EQ(msg_id, MSG_WELCOME);
  EXPECT_EQ(ok_data.get(), nullptr);
}

// 8. 測試對端關閉連線（EOF）及半殘封包遇 EOF 時能安全回傳 0
TEST_F(ProtocolTest, PeerClosedEof) {
  CloseEnd(0);

  int msg_id = 123;
  cJSON* raw_data = nullptr;
  EXPECT_EQ(recv_json(fds_[1], &msg_id, &raw_data), 0);
  EXPECT_EQ(msg_id, 0);
  EXPECT_EQ(raw_data, nullptr);

  // 另建一組連線，寫入無結尾 '\0' 之半殘封包後立即關閉寫端
  int partial_fds[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, partial_fds), 0);
  const char partial_payload[] = "{\"id\":101";
  bool wrote = WriteAll(partial_fds[0], partial_payload,
                        sizeof(partial_payload) - 1);
  close(partial_fds[0]);
  ASSERT_TRUE(wrote);

  msg_id = 456;
  raw_data = nullptr;
  int recv_ok = recv_json(partial_fds[1], &msg_id, &raw_data);
  close(partial_fds[1]);

  EXPECT_EQ(recv_ok, 0);
  EXPECT_EQ(msg_id, 0);
  EXPECT_EQ(raw_data, nullptr);
  if (raw_data != nullptr) {
    cJSON_Delete(raw_data);
  }
}

// 9. 測試單一合法封包被拆分為兩段延遲寫入（'\0' 位於第二段）時能正確重組
TEST_F(ProtocolTest, BoundaryFragmentedWrite) {
  const std::string raw_json =
      std::string("{\"id\":") + std::to_string(MSG_THROW_CARD) +
      ",\"data\":{\"card\":23,\"player\":\"東家\"}}";
  const size_t total_len = raw_json.size() + 1;  // 包含結尾 '\0'
  const size_t split_pos = raw_json.size() / 2;

  bool write_ok = false;
  std::thread writer([&]() {
    bool part1_ok = WriteAll(fds_[0], raw_json.c_str(), split_pos);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    bool part2_ok =
        WriteAll(fds_[0], raw_json.c_str() + split_pos, total_len - split_pos);
    write_ok = part1_ok && part2_ok;
  });

  int msg_id = -1;
  cJSON* raw_data = nullptr;
  int recv_ok = recv_json(fds_[1], &msg_id, &raw_data);
  CJsonPtr received = WrapCJson(raw_data);

  writer.join();

  ASSERT_TRUE(write_ok);
  ASSERT_EQ(recv_ok, 1);
  EXPECT_EQ(msg_id, MSG_THROW_CARD);
  ASSERT_NE(received.get(), nullptr);

  cJSON* card_item = cJSON_GetObjectItem(received.get(), "card");
  ASSERT_TRUE(cJSON_IsNumber(card_item));
  EXPECT_EQ(card_item->valueint, 23);
  EXPECT_STREQ(
      cJSON_GetStringValue(cJSON_GetObjectItem(received.get(), "player")),
      "東家");
  EXPECT_FALSE(HasPendingReadableData(fds_[1]));
}

}  // namespace
