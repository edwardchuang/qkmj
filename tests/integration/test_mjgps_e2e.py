"""QKMJ GPS 伺服器 (mjgps) 真實 TCP 端對端整合測試。

僅使用 Python 標準函式庫實作 NUL 結尾 JSON 協定客戶端，
直接啟動編譯後的 mjgps 伺服器行程並透過本機 TCP Socket 驗證：
1. 未驗證連線的權限檢查與防護（拒絕繞過登入執行特權或遊戲指令）
2. 新帳號註冊、SHA-512 密碼雜湊驗證與重新登入流程
3. 重複登入偵測與踢除舊連線（MSG_KILL_DUPLICATE）
4. 開桌、查詢未滿牌桌、加入牌桌、產生對局編號 (match_id) 與結算/軌跡紀錄
5. 非法使用者名稱（含空白或控制字元）立即拒絕並斷線
"""

from __future__ import annotations

import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from typing import Any
import unittest
import uuid

# 協定訊息代碼（與 common/protocol_def.h 保持一致）
# 客戶端 -> GPS 伺服器
MSG_LIST_PLAYERS = 2
MSG_LIST_TABLES = 3
MSG_SET_NOTE = 4
MSG_USER_INFO = 5
MSG_WHO_IN_TABLE = 6
MSG_JOIN_TABLE = 11
MSG_OPEN_TABLE = 12
MSG_LIST_TABLES_FREE = 13
MSG_CHECK_OPEN = 14
MSG_GAME_START_REQ = 15
MSG_WIN_GAME = 20
MSG_FIND_USER = 21
MSG_GET_USERNAME = 99
MSG_CHECK_VERSION = 100
MSG_LOGIN = 101
MSG_CHECK_PASSWORD = 102
MSG_CREATE_ACCOUNT = 103
MSG_CHANGE_PASSWORD = 104
MSG_KILL_DUPLICATE = 105
MSG_LEAVE = 200
MSG_STATUS = 201
MSG_KICK_USER = 202
MSG_LEAVE_TABLE_GPS = 205
MSG_SHUTDOWN = 500
MSG_GAME_RECORD = 900
MSG_LOG_TRACE = 901

# GPS 伺服器 -> 客戶端
MSG_LOGIN_OK = 2
MSG_WELCOME = 3
MSG_PASSWORD_FAIL = 4
MSG_NEW_USER = 5
MSG_DUPLICATE_LOGIN = 6
MSG_VERSION_ERROR = 10
MSG_JOIN_INFO = 11
MSG_OPEN_OK = 12
MSG_TEXT_MESSAGE = 101
MSG_UPDATE_MONEY = 120
MSG_JOIN_NOTIFY = 211

DEFAULT_MONEY = 40000
MAX_PACKET_BYTES = 65536
REPO_ROOT = Path(__file__).resolve().parents[2]


def is_integration_required() -> bool:
  """檢查是否強制要求執行整合測試（於 CI 中避免靜默略過）。"""
  val = os.environ.get("REQUIRE_INTEGRATION_TESTS", "").strip().lower()
  return val in ("1", "true", "yes")


def find_binary(name: str) -> Path | None:
  """依序自 QKMJ_BUILD_DIR、./build 與 ./build_release 尋找目標執行檔。"""
  env_build_dir = os.environ.get("QKMJ_BUILD_DIR", "").strip()
  candidates: list[Path] = []
  if env_build_dir:
    base = Path(env_build_dir)
    candidates.append(base / name)
    if not base.is_absolute():
      candidates.append(REPO_ROOT / base / name)
  else:
    for rel in ("build", "build_release"):
      candidates.append(Path(rel) / name)
      candidates.append(REPO_ROOT / rel / name)

  seen: set[Path] = set()
  for path in candidates:
    resolved = path.resolve()
    if resolved in seen:
      continue
    seen.add(resolved)
    if resolved.is_file() and os.access(resolved, os.X_OK):
      return resolved
  return None


def pick_free_tcp_port(host: str = "127.0.0.1") -> int:
  """向作業系統取得本機尚未使用的暫時性 TCP 連接埠。"""
  with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((host, 0))
    return int(sock.getsockname()[1])


class QkmjProtocolClient:
  """實作 QKMJ NUL 結尾 JSON 封包格式的輕量級 TCP 用戶端。

  對應 common/protocol.c 之 send_json() / recv_json() 實作：
  每個封包為 UTF-8 編碼之 `{"id": <int>, "data": <any>}` 並以單一位元組 `\\0` 結尾。
  """

  def __init__(
      self, host: str, port: int, timeout: float = 5.0
  ) -> None:
    self._host = host
    self._port = port
    self._default_timeout = timeout
    self._sock: socket.socket | None = socket.create_connection(
        (host, port), timeout=timeout
    )
    self._sock.settimeout(timeout)
    self._buf = bytearray()

  def __enter__(self) -> QkmjProtocolClient:
    return self

  def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
    self.close()

  def close(self) -> None:
    """安全關閉底層 TCP Socket。"""
    if self._sock is not None:
      try:
        self._sock.close()
      finally:
        self._sock = None

  def send_packet(
      self, msg_id: int, data: dict[str, Any] | None = None
  ) -> None:
    """序列化並傳送一筆以 NUL 結尾的 QKMJ JSON 封包。"""
    if self._sock is None:
      raise ConnectionError("Socket is already closed")
    envelope: dict[str, Any] = {"id": msg_id}
    if data is not None:
      envelope["data"] = data
    raw = (
        json.dumps(envelope, separators=(",", ":"), ensure_ascii=False).encode(
            "utf-8"
        )
        + b"\x00"
    )
    if len(raw) > MAX_PACKET_BYTES:
      raise ValueError(f"Packet exceeds {MAX_PACKET_BYTES} bytes: {len(raw)}")
    self._sock.sendall(raw)

  def recv_packet(
      self, timeout: float | None = None
  ) -> tuple[int, Any]:
    """接收並解析下一筆以 NUL 結尾的 QKMJ JSON 封包。

    若對端已關閉連線則拋出 ConnectionError；逾時則拋出 TimeoutError。
    """
    if self._sock is None:
      raise ConnectionError("Socket is already closed")

    deadline = time.monotonic() + (
        self._default_timeout if timeout is None else timeout
    )
    while True:
      nul_idx = self._buf.find(0)
      if nul_idx != -1:
        raw_packet = bytes(self._buf[:nul_idx])
        del self._buf[: nul_idx + 1]
        if not raw_packet:
          raise ValueError("Received empty NUL-terminated packet")
        parsed = json.loads(raw_packet.decode("utf-8"))
        if not isinstance(parsed, dict) or not isinstance(
            parsed.get("id"), int
        ):
          raise ValueError(f"Malformed QKMJ packet: {parsed!r}")
        return int(parsed["id"]), parsed.get("data")

      remaining = deadline - time.monotonic()
      if remaining <= 0:
        raise TimeoutError(
            f"Timed out waiting for QKMJ packet from {self._host}:{self._port}"
        )

      self._sock.settimeout(remaining)
      try:
        chunk = self._sock.recv(4096)
      except (ConnectionResetError, BrokenPipeError) as exc:
        raise ConnectionError("Connection reset by peer") from exc
      if not chunk:
        raise ConnectionError("Connection closed by server (EOF)")
      self._buf.extend(chunk)
      if len(self._buf) > MAX_PACKET_BYTES:
        raise ValueError("Incoming packet exceeded MAX_PACKET_BYTES without NUL")

  def recv_until(
      self, expected_id: int, timeout: float = 5.0
  ) -> tuple[Any, list[tuple[int, Any]]]:
    """持續接收封包直到收到指定 msg_id，並回傳 (data, 期間收到的其他封包)。"""
    collected: list[tuple[int, Any]] = []
    deadline = time.monotonic() + timeout
    while True:
      remaining = deadline - time.monotonic()
      if remaining <= 0:
        raise TimeoutError(
            f"Timed out waiting for msg_id={expected_id}; "
            f"received={collected!r}"
        )
      msg_id, data = self.recv_packet(timeout=remaining)
      if msg_id == expected_id:
        return data, collected
      collected.append((msg_id, data))

  def expect_closed(self, timeout: float = 3.0) -> None:
    """驗證伺服器端已主動關閉此 TCP 連線（讀取到 EOF 或連線重設）。"""
    if self._sock is None:
      return
    deadline = time.monotonic() + timeout
    while True:
      remaining = deadline - time.monotonic()
      if remaining <= 0:
        raise AssertionError("Expected server to close connection, but it stayed open")
      self._sock.settimeout(remaining)
      try:
        chunk = self._sock.recv(4096)
      except (ConnectionResetError, BrokenPipeError):
        return
      if not chunk:
        return
      self._buf.extend(chunk)
      # 若仍有未讀的殘餘文字訊息，繼續讀取直到對端送出 FIN
      while (nul_idx := self._buf.find(0)) != -1:
        del self._buf[: nul_idx + 1]


class TestMjgpsE2E(unittest.TestCase):
  """mjgps 伺服器真實 TCP + MongoDB 端對端整合測試。"""

  server_proc: subprocess.Popen[bytes] | None = None
  server_port: int = 0
  server_log_file: Any = None
  server_log_path: str = ""

  @classmethod
  def _fail_or_skip(cls, message: str) -> None:
    if is_integration_required():
      raise AssertionError(message)
    raise unittest.SkipTest(message)

  @classmethod
  def _read_server_log(cls) -> str:
    if not cls.server_log_path or not os.path.exists(cls.server_log_path):
      return ""
    try:
      with open(cls.server_log_path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()
    except OSError:
      return ""

  @classmethod
  def setUpClass(cls) -> None:
    mjgps_bin = find_binary("mjgps")
    if mjgps_bin is None:
      cls._fail_or_skip(
          "mjgps binary not found (set QKMJ_BUILD_DIR or build ./build/mjgps)"
      )
      return

    cls.server_port = pick_free_tcp_port("127.0.0.1")
    env = os.environ.copy()
    env["PORT"] = str(cls.server_port)
    env.setdefault("MONGO_URI", "mongodb://localhost:27017")

    # 將伺服器輸出導向暫存檔，避免測試期間因管線緩衝區滿載而阻塞
    cls.server_log_file = tempfile.NamedTemporaryFile(
        prefix="mjgps_e2e_", suffix=".log", delete=False
    )
    cls.server_log_path = cls.server_log_file.name

    cls.server_proc = subprocess.Popen(
        [str(mjgps_bin)],
        env=env,
        stdout=cls.server_log_file,
        stderr=subprocess.STDOUT,
    )

    # 輪詢等待伺服器開啟 TCP 監聽埠，若行程提前結束（例如無法連線 MongoDB）則立即中止
    deadline = time.monotonic() + 8.0
    ready = False
    while time.monotonic() < deadline:
      exit_code = cls.server_proc.poll()
      if exit_code is not None:
        cls._cleanup_server()
        log_output = cls._read_server_log().strip()
        cls._remove_log_file()
        cls._fail_or_skip(
            f"mjgps exited immediately (code={exit_code}), likely unreachable "
            f"MongoDB ({env['MONGO_URI']}): {log_output}"
        )
        return
      try:
        with socket.create_connection(("127.0.0.1", cls.server_port), timeout=0.2):
          ready = True
          break
      except OSError:
        time.sleep(0.05)

    if not ready:
      cls._cleanup_server()
      log_output = cls._read_server_log().strip()
      cls._remove_log_file()
      cls._fail_or_skip(
          f"mjgps did not start listening on 127.0.0.1:{cls.server_port} "
          f"within timeout. Logs:\n{log_output}"
      )

  @classmethod
  def _cleanup_server(cls) -> None:
    if cls.server_proc is not None:
      if cls.server_proc.poll() is None:
        cls.server_proc.terminate()
        try:
          cls.server_proc.wait(timeout=5.0)
        except subprocess.TimeoutExpired:
          cls.server_proc.kill()
          cls.server_proc.wait(timeout=5.0)
      cls.server_proc = None
    if cls.server_log_file is not None:
      try:
        cls.server_log_file.close()
      finally:
        cls.server_log_file = None

  @classmethod
  def _remove_log_file(cls) -> None:
    if cls.server_log_path and os.path.exists(cls.server_log_path):
      try:
        os.remove(cls.server_log_path)
      except OSError:
        pass
    cls.server_log_path = ""

  @classmethod
  def tearDownClass(cls) -> None:
    cls._cleanup_server()
    cls._remove_log_file()

  def _connect(self) -> QkmjProtocolClient:
    return QkmjProtocolClient("127.0.0.1", self.server_port, timeout=5.0)

  @staticmethod
  def _unique_username(prefix: str = "it") -> str:
    """產生每次執行唯一的使用者名稱（確保長度 <= 19 字元以符合 name[20] 上限）。"""
    return f"{prefix}_{uuid.uuid4().hex[:8]}"

  def _register_and_login(
      self, client: QkmjProtocolClient, username: str, password: str
  ) -> dict[str, Any]:
    """完成新帳號註冊並登入大廳，回傳 MSG_UPDATE_MONEY 內容。"""
    client.send_packet(MSG_CHECK_VERSION, {"version": "200"})
    client.send_packet(MSG_GET_USERNAME, {"username": "e2e_test"})
    client.send_packet(MSG_LOGIN, {"name": username})

    msg_id, _ = client.recv_packet()
    self.assertEqual(
        msg_id, MSG_NEW_USER, f"Expected MSG_NEW_USER for fresh user {username}"
    )

    client.send_packet(MSG_CREATE_ACCOUNT, {"password": password})
    client.recv_until(MSG_WELCOME)
    money_data, _ = client.recv_until(MSG_UPDATE_MONEY)
    self.assertIsInstance(money_data, dict)
    return money_data

  def test_auth_bypass_rejected(self) -> None:
    """未完成密碼驗證之連線嘗試呼叫特權或遊戲指令，伺服器須拒絕斷線並維持存活。"""
    forbidden_commands: list[tuple[str, int, dict[str, Any] | None]] = [
        ("MSG_SHUTDOWN", MSG_SHUTDOWN, None),
        ("MSG_KICK_USER", MSG_KICK_USER, {"name": "victim"}),
        ("MSG_WIN_GAME", MSG_WIN_GAME, {"winner_id": 1, "money": 999999}),
    ]

    for label, cmd_id, payload in forbidden_commands:
      with self.subTest(command=label):
        with self._connect() as client:
          client.send_packet(MSG_LOGIN, {"name": "mjgps"})
          reply_id, _ = client.recv_packet()
          self.assertIn(reply_id, (MSG_LOGIN_OK, MSG_NEW_USER))

          # 未傳送密碼即直接呼叫需登入指令，伺服器必須立即關閉連線
          client.send_packet(cmd_id, payload)
          client.expect_closed()

    # 驗證伺服器仍正常運行且能接受新連線
    self.assertIsNotNone(self.server_proc)
    assert self.server_proc is not None
    self.assertIsNone(
        self.server_proc.poll(), "mjgps should still be running after bypass attempts"
    )
    probe_user = self._unique_username("probe")
    with self._connect() as probe:
      probe.send_packet(MSG_LOGIN, {"name": probe_user})
      msg_id, _ = probe.recv_packet()
      self.assertEqual(msg_id, MSG_NEW_USER)
      probe.send_packet(MSG_LEAVE)
      probe.expect_closed()

  def test_register_login_and_password_verification(self) -> None:
    """驗證新帳號註冊、大於 14 字元之 SHA-512 密碼雜湊與錯誤/正確密碼登入。"""
    username = self._unique_username("reg")
    # 使用大於 14 字元的長密碼，確認 crypt() 採用 SHA-512 而非傳統 8 字元截斷
    long_password = "QkmjSha512LongPass_Alpha99"

    with self._connect() as client:
      money_data = self._register_and_login(client, username, long_password)
      self.assertEqual(money_data.get("money"), DEFAULT_MONEY)
      self.assertGreater(money_data.get("user_id", 0), 0)
      client.send_packet(MSG_LEAVE)
      client.expect_closed()

    # 重新連線驗證錯誤密碼與正確密碼
    with self._connect() as client:
      client.send_packet(MSG_CHECK_VERSION, {"version": "200"})
      client.send_packet(MSG_GET_USERNAME, {"username": "e2e_test"})
      client.send_packet(MSG_LOGIN, {"name": username})

      msg_id, _ = client.recv_packet()
      self.assertEqual(msg_id, MSG_LOGIN_OK)

      # 完全不同的錯誤密碼須回傳 MSG_PASSWORD_FAIL
      client.send_packet(
          MSG_CHECK_PASSWORD, {"password": "WrongPassword_CompletelyDifferent"}
      )
      fail_id, _ = client.recv_packet()
      self.assertEqual(fail_id, MSG_PASSWORD_FAIL)

      # Linux 環境下進一步驗證前 19 字元相同但尾端不同之密碼亦被拒絕（證實 SHA-512 無 8 字元截斷）
      if sys.platform.startswith("linux"):
        same_prefix_wrong = long_password[:-4] + "DIFF"
        client.send_packet(MSG_CHECK_PASSWORD, {"password": same_prefix_wrong})
        fail_id2, _ = client.recv_packet()
        self.assertEqual(fail_id2, MSG_PASSWORD_FAIL)

      # 正確長密碼須登入成功並收到 MSG_WELCOME 與金額同步
      client.send_packet(MSG_CHECK_PASSWORD, {"password": long_password})
      client.recv_until(MSG_WELCOME)
      money_data, _ = client.recv_until(MSG_UPDATE_MONEY)
      self.assertEqual(money_data.get("money"), DEFAULT_MONEY)

      client.send_packet(MSG_LEAVE)
      client.expect_closed()

  def test_duplicate_login_and_kill_duplicate(self) -> None:
    """驗證重複登入偵測 (MSG_DUPLICATE_LOGIN) 與剔除舊連線 (MSG_KILL_DUPLICATE)。"""
    username = self._unique_username("dup")
    password = "DuplicateLoginPass_2026!"

    with self._connect() as first_client, self._connect() as second_client:
      self._register_and_login(first_client, username, password)

      # 第二條連線以相同帳號登入，應收到 MSG_DUPLICATE_LOGIN (6)
      second_client.send_packet(MSG_CHECK_VERSION, {"version": "200"})
      second_client.send_packet(MSG_GET_USERNAME, {"username": "e2e_dup"})
      second_client.send_packet(MSG_LOGIN, {"name": username})
      msg_id, _ = second_client.recv_packet()
      self.assertEqual(msg_id, MSG_LOGIN_OK)

      second_client.send_packet(MSG_CHECK_PASSWORD, {"password": password})
      dup_id, _ = second_client.recv_packet()
      self.assertEqual(dup_id, MSG_DUPLICATE_LOGIN)

      # 送出 MSG_KILL_DUPLICATE (105) 後，第二條連線取得 MSG_WELCOME 且第一條連線被關閉
      second_client.send_packet(MSG_KILL_DUPLICATE)
      second_client.recv_until(MSG_WELCOME)
      second_client.recv_until(MSG_UPDATE_MONEY)
      first_client.expect_closed()

      second_client.send_packet(MSG_LEAVE)
      second_client.expect_closed()

  def test_table_lifecycle_and_match_id(self) -> None:
    """驗證完整牌桌生命週期：開桌、查詢、入桌、產生 match_id、結算與軌跡回報。"""
    user_a = self._unique_username("host")
    user_b = self._unique_username("join")
    password = "TableLifecyclePass_2026!"
    table_port = 15555

    with self._connect() as client_a, self._connect() as client_b:
      money_a = self._register_and_login(client_a, user_a, password)
      self._register_and_login(client_b, user_b, password)
      user_a_id = int(money_a["user_id"])

      # 玩家 A 檢查開桌資格並正式開桌
      client_a.send_packet(MSG_CHECK_OPEN)
      client_a.recv_until(MSG_OPEN_OK)

      client_a.send_packet(MSG_OPEN_TABLE, {"port": table_port})
      # handle_open_table 會先同步餘額 (MSG_UPDATE_MONEY)，收到後可確定牌桌已建立
      client_a.recv_until(MSG_UPDATE_MONEY)

      # 玩家 B 查詢未滿牌桌列表，確認包含玩家 A 的牌桌
      client_b.send_packet(MSG_LIST_TABLES_FREE)
      table_lines: list[str] = []
      deadline = time.monotonic() + 5.0
      while time.monotonic() < deadline:
        msg_id, data = client_b.recv_packet(timeout=deadline - time.monotonic())
        if msg_id == MSG_TEXT_MESSAGE and isinstance(data, dict):
          text = str(data.get("text", ""))
          table_lines.append(text)
          if text.startswith("共 ") and text.endswith(" 桌"):
            break
      self.assertTrue(
          any(user_a in line for line in table_lines),
          f"Expected table host {user_a} in free table list: {table_lines!r}",
      )

      # 玩家 B 加入玩家 A 的牌桌
      client_b.send_packet(MSG_JOIN_TABLE, {"table_leader": user_a})

      notify_data, _ = client_a.recv_until(MSG_JOIN_NOTIFY)
      self.assertEqual(notify_data.get("name"), user_b)

      join_info, _ = client_b.recv_until(MSG_JOIN_INFO)
      self.assertEqual(join_info.get("status"), 0)
      self.assertEqual(join_info.get("port"), table_port)
      self.assertTrue(join_info.get("ip"))

      # 玩家 A 請求開局並驗證 12 碼大寫十六進位 match_id
      client_a.send_packet(MSG_GAME_START_REQ)
      start_data, _ = client_a.recv_until(MSG_GAME_START_REQ)
      self.assertIsInstance(start_data, dict)
      match_id = str(start_data.get("match_id", ""))
      self.assertRegex(match_id, r"^[0-9A-F]{12}$")

      # 玩家 A 回報牌局勝負、對局紀錄與 AI 決策軌跡
      updated_money = DEFAULT_MONEY + 1200
      client_a.send_packet(
          MSG_WIN_GAME, {"winner_id": user_a_id, "money": updated_money}
      )
      client_a.send_packet(
          MSG_GAME_RECORD,
          {
              "match_id": match_id,
              "winner": user_a,
              "loser": user_b,
              "tai": 3,
              "money_delta": 1200,
          },
      )
      client_a.send_packet(
          MSG_LOG_TRACE,
          {
              "level": "ai_trace",
              "match_id": match_id,
              "user_id": user_a,
              "type": "decision",
              "action": "discard",
              "card": 41,
          },
      )

      # 透過 MSG_STATUS 確認伺服器已順利處理上述封包且餘額同步更新
      client_a.send_packet(MSG_STATUS)
      client_a.recv_until(MSG_WELCOME)
      synced_money, _ = client_a.recv_until(MSG_UPDATE_MONEY)
      self.assertEqual(synced_money.get("money"), updated_money)

      # 雙方依序離桌並離線
      client_b.send_packet(MSG_LEAVE_TABLE_GPS)
      client_b.send_packet(MSG_LEAVE)
      client_b.expect_closed()

      client_a.send_packet(MSG_LEAVE_TABLE_GPS)
      client_a.send_packet(MSG_LEAVE)
      client_a.expect_closed()

  def test_invalid_username_rejected(self) -> None:
    """含空白、控制字元或空字串之使用者名稱須收到 Invalid username! 並立即斷線。"""
    invalid_names = [
        "bad user",
        "bad\nuser",
        "bad\tuser",
        "bad\x7fuser",
        "",
    ]
    for bad_name in invalid_names:
      with self.subTest(username=bad_name):
        with self._connect() as client:
          client.send_packet(MSG_LOGIN, {"name": bad_name})
          msg_id, data = client.recv_packet()
          self.assertEqual(msg_id, MSG_TEXT_MESSAGE)
          self.assertIsInstance(data, dict)
          self.assertEqual(data.get("text"), "Invalid username!")
          client.expect_closed()


if __name__ == "__main__":
  unittest.main()
