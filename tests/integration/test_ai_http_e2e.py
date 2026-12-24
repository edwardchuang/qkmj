"""QKMJ AI 用戶端 (ai_debug / libcurl) 真實 HTTP 端對端整合測試。

僅使用 Python 標準函式庫建立本機 ThreadingHTTPServer，無須 MongoDB 或 GCP 憑證，
直接執行編譯後的真實 ai_debug C 執行檔驗證：
1. 本地 ADK HTTP 往返：Session 註冊與 /run 決策請求格式、Gemini thought 多片段回應解析
2. Vertex AI Reasoning Engine HTTP 往返：Bearer 驗證標頭、async_create_session 與 query
3. HTTP 500 錯誤情境下安全降級（不崩潰並回傳 ACTION : NONE）
"""

from __future__ import annotations

from http.server import BaseHTTPRequestHandler
from http.server import ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import threading
from typing import Any
from typing import Callable
import unittest

REPO_ROOT = Path(__file__).resolve().parents[2]
ANSI_ESCAPE_RE = re.compile(r"\x1b\[[0-9;]*m")
UUID_V4_RE = re.compile(
    r"^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$"
)
LOCAL_SESSION_PATH_RE = re.compile(
    r"^/apps/agent/users/DebugUser/sessions/([^/]+)$"
)


def is_integration_required() -> bool:
  """檢查是否強制要求執行整合測試（於 CI 中避免靜默略過）。"""
  val = os.environ.get("REQUIRE_INTEGRATION_TESTS", "").strip().lower()
  return val in ("1", "true", "yes")


def find_ai_debug_binary() -> Path | None:
  """依序自 QKMJ_BUILD_DIR、./build 與 ./build_release 尋找 ai_debug 執行檔。"""
  env_build_dir = os.environ.get("QKMJ_BUILD_DIR", "").strip()
  candidates: list[Path] = []
  if env_build_dir:
    base = Path(env_build_dir)
    candidates.append(base / "ai_debug")
    if not base.is_absolute():
      candidates.append(REPO_ROOT / base / "ai_debug")
  else:
    for rel in ("build", "build_release"):
      candidates.append(Path(rel) / "ai_debug")
      candidates.append(REPO_ROOT / rel / "ai_debug")

  seen: set[Path] = set()
  for path in candidates:
    resolved = path.resolve()
    if resolved in seen:
      continue
    seen.add(resolved)
    if resolved.is_file() and os.access(resolved, os.X_OK):
      return resolved
  return None


def strip_ansi(text: str) -> str:
  """移除終端機 ANSI 色彩控制碼以便進行穩定的輸出斷言。"""
  return ANSI_ESCAPE_RE.sub("", text)


def pick_unused_port() -> int:
  """取得一個立即關閉的未佔用連接埠（供隔離外部 HTTP 請求時使用）。"""
  with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
    sock.bind(("127.0.0.1", 0))
    return int(sock.getsockname()[1])


class RecordedRequest:
  """封裝模擬 HTTP 伺服器收到的單筆請求紀錄。"""

  def __init__(
      self,
      method: str,
      path: str,
      headers: dict[str, str],
      body: bytes,
  ) -> None:
    self.method = method
    self.path = path
    self.headers = headers
    self.body = body

  def json_body(self) -> Any:
    """將請求本文解析為 JSON 物件。"""
    return json.loads(self.body.decode("utf-8"))


ResponseBuilder = Callable[
    [RecordedRequest], tuple[int, dict[str, Any] | list[Any] | str]
]


class _MockAIServer:
  """執行於背景執行緒的本機 HTTP 模擬伺服器。"""

  def __init__(self, handler_fn: ResponseBuilder) -> None:
    self._handler_fn = handler_fn
    self._lock = threading.Lock()
    self.requests: list[RecordedRequest] = []

    parent = self

    class _Handler(BaseHTTPRequestHandler):
      def do_POST(self) -> None:  # pylint: disable=invalid-name
        content_len = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(content_len) if content_len > 0 else b""
        headers = {k.lower(): v for k, v in self.headers.items()}
        rec = RecordedRequest("POST", self.path, headers, body)
        with parent._lock:
          parent.requests.append(rec)

        status, resp_payload = parent._handler_fn(rec)
        if isinstance(resp_payload, str):
          raw = resp_payload.encode("utf-8")
          content_type = "text/plain; charset=utf-8"
        else:
          raw = json.dumps(resp_payload, ensure_ascii=False).encode("utf-8")
          content_type = "application/json; charset=utf-8"

        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

      def log_message(self, format: str, *args: Any) -> None:  # noqa: A002
        # 測試期間靜音標準請求存取日誌，維持測試輸出整潔
        return

    self._server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    self.port = int(self._server.server_address[1])
    self._thread = threading.Thread(
        target=self._server.serve_forever, daemon=True
    )

  def __enter__(self) -> _MockAIServer:
    self._thread.start()
    return self

  def __exit__(self, exc_type: Any, exc_val: Any, exc_tb: Any) -> None:
    self._server.shutdown()
    self._server.server_close()
    self._thread.join(timeout=5.0)


class TestAIHttpE2E(unittest.TestCase):
  """編譯後之 ai_debug 與真實 libcurl HTTP 端對端整合測試。"""

  ai_debug_bin: Path | None = None

  @classmethod
  def setUpClass(cls) -> None:
    cls.ai_debug_bin = find_ai_debug_binary()
    if cls.ai_debug_bin is None:
      msg = (
          "ai_debug binary not found "
          "(set QKMJ_BUILD_DIR or build ./build/ai_debug)"
      )
      if is_integration_required():
        raise AssertionError(msg)
      raise unittest.SkipTest(msg)

  def _build_clean_env(self, extra_env: dict[str, str]) -> dict[str, str]:
    """建立不受宿主管線或雲端環境變數污染的子行程環境。"""
    env = os.environ.copy()
    for key in (
        "AI_MODE",
        "AI_ENDPOINT",
        "AI_AGENTENGINE_REGION",
        "AI_AGENTENGINE_PROJECTID",
        "AI_AGENTENGINE_RESOURCEID",
        "AI_TOKEN",
        "AI_DEBUG",
        "AI_DEBUG_LOG",
        "AI_INSECURE_TLS",
        "HTTP_PROXY",
        "HTTPS_PROXY",
        "ALL_PROXY",
        "http_proxy",
        "https_proxy",
        "all_proxy",
    ):
      env.pop(key, None)

    # 確保本機模擬伺服器連線不經過 Proxy，同時讓非本機位址（如 metadata.google.internal）
    # 立即失敗而不覆寫測試用 AI_TOKEN 或造成 5 秒逾時
    dead_proxy_port = pick_unused_port()
    env["no_proxy"] = "127.0.0.1,localhost"
    env["NO_PROXY"] = "127.0.0.1,localhost"
    env["http_proxy"] = f"http://127.0.0.1:{dead_proxy_port}"
    env.update(extra_env)
    return env

  def _run_ai_debug(
      self, args: list[str], extra_env: dict[str, str]
  ) -> subprocess.CompletedProcess[str]:
    assert self.ai_debug_bin is not None
    return subprocess.run(
        [str(self.ai_debug_bin), *args],
        env=self._build_clean_env(extra_env),
        capture_output=True,
        text=True,
        timeout=20,
        check=False,
    )

  def test_local_adk_http_roundtrip(self) -> None:
    """驗證本地 ADK 模式之 Session 註冊、/run 狀態序列化與 Gemini 多段思考回應解析。"""

    def handler(req: RecordedRequest) -> tuple[int, dict[str, Any] | list[Any]]:
      if LOCAL_SESSION_PATH_RE.match(req.path):
        return 200, {"status": "ok"}
      if req.path == "/run":
        return 200, [
            {
                "content": {
                    "parts": [
                        {
                            "thought": True,
                            "text": (
                                '先評估孤張紅中，暫不 {"action":"pass"}，改丟 41'
                            ),
                        },
                        {
                            "text": '```json\n{"action":"discard","card":41}\n```',
                        },
                    ]
                }
            }
        ]
      return 404, {"error": f"unexpected path {req.path}"}

    with _MockAIServer(handler) as server:
      proc = self._run_ai_debug(
          [],
          {"AI_ENDPOINT": f"http://127.0.0.1:{server.port}"},
      )

      self.assertEqual(
          proc.returncode,
          0,
          f"ai_debug failed (rc={proc.returncode})\n"
          f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}",
      )

      # 驗證收到兩筆 POST：先 Session 註冊，再 /run 決策請求
      self.assertEqual(len(server.requests), 2)
      reg_req, run_req = server.requests

      reg_match = LOCAL_SESSION_PATH_RE.match(reg_req.path)
      self.assertIsNotNone(
          reg_match, f"Unexpected registration path: {reg_req.path}"
      )
      assert reg_match is not None
      session_id = reg_match.group(1)
      self.assertRegex(session_id, UUID_V4_RE)
      self.assertEqual(reg_req.json_body(), {})

      self.assertEqual(run_req.path, "/run")
      run_payload = run_req.json_body()
      self.assertEqual(run_payload.get("appName"), "agent")
      self.assertEqual(run_payload.get("userId"), "DebugUser")
      self.assertEqual(run_payload.get("sessionId"), session_id)

      # 展開巢狀標準牌局狀態 JSON 並驗證關鍵欄位
      inner_text = run_payload["newMessage"]["parts"][0]["text"]
      state = json.loads(inner_text)
      self.assertEqual(state.get("cmd"), "decision")
      self.assertEqual(state["context"].get("round_wind"), 1)
      self.assertEqual(state["context"].get("phase"), "discard")
      self.assertEqual(len(state["players"]), 4)
      self.assertEqual(len(state["players"][0]["hand"]), 16)
      self.assertIsInstance(state["players"][0]["discards"], list)

      # 驗證 ai_debug 解析結果輸出 ACTION : DISCARD 與 CARD : 41
      clean_out = strip_ansi(proc.stdout)
      self.assertRegex(clean_out, r"ACTION\s*:\s*DISCARD\b")
      self.assertRegex(clean_out, r"CARD\s*:\s*41\b")

  def test_reasoning_engine_http_roundtrip(self) -> None:
    """驗證 Vertex AI Reasoning Engine 模式之 Bearer 驗證、Session 建立與 claim 查詢。"""
    re_path = (
        "/v1/projects/p/locations/us-central1/reasoningEngines/123:query"
    )

    def handler(req: RecordedRequest) -> tuple[int, dict[str, Any]]:
      if req.path != re_path:
        return 404, {"error": f"unexpected path {req.path}"}
      payload = req.json_body()
      method = payload.get("class_method")
      if method == "async_create_session":
        return 200, {"output": "sess-re-42"}
      if method == "query":
        return 200, {
            "content": {
                "parts": [
                    {"thought": True, "text": "thinking..."},
                    {"text": '{"action":"pong","card":25}'},
                ]
            }
        }
      return 400, {"error": f"unknown class_method {method}"}

    with _MockAIServer(handler) as server:
      endpoint = f"http://127.0.0.1:{server.port}{re_path}"
      proc = self._run_ai_debug(
          ["claim"],
          {
              "AI_ENDPOINT": endpoint,
              "AI_TOKEN": "test-bearer-token",
          },
      )

      self.assertEqual(
          proc.returncode,
          0,
          f"ai_debug claim failed (rc={proc.returncode})\n"
          f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}",
      )

      self.assertEqual(len(server.requests), 2)
      reg_req, query_req = server.requests

      # 驗證兩筆請求皆攜帶正確的 Authorization: Bearer 標頭
      self.assertEqual(
          reg_req.headers.get("authorization"), "Bearer test-bearer-token"
      )
      self.assertEqual(
          query_req.headers.get("authorization"), "Bearer test-bearer-token"
      )

      reg_body = reg_req.json_body()
      self.assertEqual(reg_body.get("class_method"), "async_create_session")
      self.assertEqual(reg_body.get("input", {}).get("user_id"), "DebugUser")

      query_body = query_req.json_body()
      self.assertEqual(query_body.get("class_method"), "query")
      query_input = query_body.get("input", {})
      self.assertEqual(query_input.get("session_id"), "sess-re-42")
      self.assertIsInstance(query_input.get("message"), str)

      # 驗證 input.message 內含合法的 claim 階段狀態 JSON
      inner_state = json.loads(query_input["message"])
      self.assertEqual(inner_state.get("cmd"), "decision")
      self.assertEqual(inner_state["context"].get("phase"), "claim")
      self.assertEqual(inner_state["event"].get("new_card"), 25)
      self.assertEqual(inner_state["event"].get("from_seat"), 2)

      # 驗證 ai_debug 正確解析 PONG / 25
      clean_out = strip_ansi(proc.stdout)
      self.assertRegex(clean_out, r"ACTION\s*:\s*PONG\b")
      self.assertRegex(clean_out, r"CARD\s*:\s*25\b")

  def test_http_error_graceful_fallback(self) -> None:
    """驗證 /run 回傳 HTTP 500 時 ai_debug 安全降級不崩潰並回傳 ACTION : NONE。"""

    def handler(req: RecordedRequest) -> tuple[int, dict[str, Any]]:
      if LOCAL_SESSION_PATH_RE.match(req.path):
        return 200, {"status": "ok"}
      if req.path == "/run":
        return 500, {"error": "simulated internal server error"}
      return 404, {"error": f"unexpected path {req.path}"}

    with _MockAIServer(handler) as server:
      proc = self._run_ai_debug(
          [],
          {"AI_ENDPOINT": f"http://127.0.0.1:{server.port}"},
      )

      self.assertEqual(
          proc.returncode,
          0,
          f"ai_debug crashed on HTTP 500 (rc={proc.returncode})\n"
          f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}",
      )
      self.assertEqual(len(server.requests), 2)
      self.assertEqual(server.requests[1].path, "/run")

      clean_out = strip_ansi(proc.stdout)
      self.assertRegex(clean_out, r"ACTION\s*:\s*NONE\b")


if __name__ == "__main__":
  unittest.main()
