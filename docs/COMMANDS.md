# QKMJ Protocol Commands (QKMJ 通訊協定指令)

This document describes the TCP/IP communication protocol between the QKMJ client (`qkmj`), the GPS lobby server (`mjgps`), and P2P table hosts. All command IDs are defined in `common/protocol_def.h` and framed by `common/protocol.c`. For complete JSON payload schemas, see [PROTOCOL_MAPPING.md](PROTOCOL_MAPPING.md).

本文件描述 QKMJ 客戶端（`qkmj`）、GPS 大廳伺服器（`mjgps`）與 P2P 牌桌主機之間的 TCP/IP 通訊協定。所有指令代碼皆定義於 `common/protocol_def.h` 並由 `common/protocol.c` 負責封裝與解析。完整的 JSON 欄位規格請參閱 [PROTOCOL_MAPPING.md](PROTOCOL_MAPPING.md)。

---

## 1. Packet Framing & Transport (封包格式與傳輸機制)

All client-server and P2P messages use **NUL-terminated compact JSON packets** (`send_json()` / `recv_json()` in `common/protocol.c`), replacing the legacy 3-digit string/binary framing:

所有客戶端與伺服器及 P2P 牌桌之間的通訊皆採用 **以 `\0`（NUL）結尾的精簡 JSON 封包**（實作於 `common/protocol.c` 的 `send_json()` 與 `recv_json()`），已全面取代舊版 3 位數文字／二進位格式：

```text
{"id":<int>,"data":{...}}\0
```

When a command carries no payload (`data == NULL`), the `"data"` key is omitted:

當指令不帶附加資料（`data == NULL`）時，封包省略 `"data"` 欄位：

```text
{"id":<int>}\0
```

### Framing & Timeout Constraints (封包大小與逾時保護)

*   **Encoding (編碼):** UTF-8 (migrated from Big-5 / 已由 Big-5 全面遷移至 UTF-8).
*   **Maximum Packet Size (最大封包上限):** `MAX_JSON_PACKET_SIZE = 65536` bytes including the trailing `\0` byte (up to 65,535 bytes of JSON text + 1 NUL byte). Oversized packets are rejected before writing.
    單一封包緩衝區上限為 `65536` 位元組（含結尾 `\0`，即 JSON 本體最多 65,535 位元組）；超過上限會在傳送前直接拒絕。
*   **I/O Multiplexing & Deadlines (非阻塞輪詢與逾時保護):** Uses POSIX `poll()` with `CLOCK_MONOTONIC` overall deadlines (`SEND_TIMEOUT_MS = 2000` ms, `RECV_TIMEOUT_MS = 5000` ms) to handle partial reads/writes, `EINTR`/`EAGAIN`, and slowloris protection.
    底層採用 POSIX `poll()` 搭配 `CLOCK_MONOTONIC` 整體截止時間（傳送逾時 `2000` 毫秒、接收逾時 `5000` 毫秒），完整處理部分讀寫、`EINTR`/`EAGAIN` 與慢速連線防護。
*   **Boundary Scanning (封包邊界偵測):** `recv_json()` peeks in `4096`-byte chunks (`MSG_PEEK`) to locate `\0` so pipelined frames are cleanly separated without over-reading into the next packet.
    接收端透過 `MSG_PEEK`（每次 4096 位元組）尋找 `\0` 邊界，確保連續管線化封包能精準切分而不超讀下一筆資料。

---

## 2. Authentication Flow & Security Enforcement (連線驗證流程與安全控管)

### Handshake Flow (連線與登入流程)

1.  **Connect & Handshake (建立連線與版本回報):** Upon TCP connection to `mjgps` (default `127.0.0.1:7001`), the client immediately sends `100` (`MSG_CHECK_VERSION` with `version` and `build` git hash), `99` (`MSG_GET_USERNAME` with OS username), and `101` (`MSG_LOGIN` with player nickname).
    客戶端連線至 `mjgps`（預設 `127.0.0.1:7001`）後，依序送出 `100`（`MSG_CHECK_VERSION`，含版本與建置雜湊）、`99`（`MSG_GET_USERNAME`，系統帳號）與 `101`（`MSG_LOGIN`，玩家名稱）。
2.  **Account Lookup (帳號查詢):**
    *   Existing account -> Server replies `2` (`MSG_LOGIN_OK`); client prompts for password and sends `102` (`MSG_CHECK_PASSWORD`).
        既有帳號 -> 伺服器回覆 `2`（`MSG_LOGIN_OK`）；客戶端輸入密碼後送出 `102`（`MSG_CHECK_PASSWORD`）。
    *   New account -> Server replies `5` (`MSG_NEW_USER`); client confirms registration and sends `103` (`MSG_CREATE_ACCOUNT`).
        新帳號 -> 伺服器回覆 `5`（`MSG_NEW_USER`）；客戶端確認註冊後送出 `103`（`MSG_CREATE_ACCOUNT`）。
3.  **Password Hashing & Duplicate Detection (密碼雜湊與重複登入偵測):**
    *   New/updated passwords are hashed by `genpasswd()` using **SHA-512 `crypt()`** (`$6$<16-char /dev/urandom salt>$`, with automatic fallback if `$6$` is unsupported by the host `crypt()`).
        新註冊與變更密碼時由 `genpasswd()` 採用 **SHA-512 `crypt()`**（`$6$` 搭配 `/dev/urandom` 產生之 16 字元隨機鹽）雜湊儲存。
    *   `checkpasswd()` verifies passwords via `crypt(input, stored_hash)` and constant-time `safe_strcmp()`, maintaining full **backward compatibility with legacy 13-character DES hashes**.
        `checkpasswd()` 直接將輸入明文與資料庫雜湊值交由 `crypt()` 並以固定時間比對函式 `safe_strcmp()` 驗證，同時相容舊版 13 字元 DES 雜湊與新版 SHA-512（`$6$`）雜湊。
    *   If the account is already logged in, `mjgps` sets `login = 3` and sends `6` (`MSG_DUPLICATE_LOGIN`); client may send `105` (`MSG_KILL_DUPLICATE`) to disconnect the older session.
        若該帳號已於他處上線，伺服器會設定狀態為 `login = 3` 並回傳 `6`（`MSG_DUPLICATE_LOGIN`）；客戶端可送出 `105`（`MSG_KILL_DUPLICATE`）踢除舊連線。
4.  **Enter Lobby (進入大廳):** Server verifies client version (`>= "093"`), creates the MongoDB `active_sessions` record (`LOBBY`), sends announcements (`print_news()`), online stats, `3` (`MSG_WELCOME`), and `120` (`MSG_UPDATE_MONEY`). Client then sends `4` (`MSG_SET_NOTE`) and invokes `ai_maybe_auto_enable()`.
    驗證通過後，伺服器檢查版本（須 `>= "093"`）、於 MongoDB `active_sessions` 建立 `LOBBY` 工作階段，並依序送出公告、上線統計、`3`（`MSG_WELCOME`）與 `120`（`MSG_UPDATE_MONEY`）；客戶端隨即送出 `4`（`MSG_SET_NOTE`）並於需要時自動啟用 AI 模式。

### Pre-Auth vs Authenticated Command Enforcement (驗證前／後指令權限控管)

In `qkmjserver/mjgps.c:dispatch_player_command()`, the server enforces a strict authentication gate (`is_pre_auth_command()`):

`qkmjserver/mjgps.c` 中的 `dispatch_player_command()` 透過 `is_pre_auth_command()` 強制執行登入狀態控管：

*   **Pre-Auth Commands (`login != 2` allowed / 未登入前允許):** ONLY `99` (`MSG_GET_USERNAME`), `100` (`MSG_CHECK_VERSION`), `101` (`MSG_LOGIN`), `102` (`MSG_CHECK_PASSWORD`), `103` (`MSG_CREATE_ACCOUNT`), `105` (`MSG_KILL_DUPLICATE`), and `200` (`MSG_LEAVE`).
*   **Authenticated Commands (`login == 2` required / 必須完成登入):** All other GPS commands (including `104` `MSG_CHANGE_PASSWORD`, table/lobby commands, `15`, `20`, `900`, `901`, and admin commands). Sending any authenticated command prior to `login == 2` causes `mjgps` to log an unauthorized warning and **immediately close the connection**.
    其餘所有 GPS 指令（含 `104` 變更密碼、大廳／牌桌操作、`15`、`20`、`900`、`901` 與管理指令）皆要求 `login == 2`；未完成驗證即發送者將被伺服器記錄警告並**立即斷線**。
*   **Additional Role Checks (進階角色檢查):**
    *   `20` (`MSG_WIN_GAME`): Allowed only for active table hosts (`player[id].serv > 0`). 僅限目前開桌桌長回報結算。
    *   `7` (`MSG_BROADCAST`), `202` (`MSG_KICK_USER`), `500` (`MSG_SHUTDOWN`): Allowed only for admin user `"mjgps"` (`ADMIN_USER`). 僅限系統管理員帳號 `mjgps` 執行。

---

## 3. Client -> GPS Server Commands (客戶端 -> GPS 伺服器)

| ID | Macro (`protocol_def.h`) | Auth | JSON `data` Fields | Description (EN / 繁體中文說明) |
| :--- | :--- | :--- | :--- | :--- |
| 99 | `MSG_GET_USERNAME` | Pre-Auth | `{"username": str}` | Report OS username for connection logging & ban check / 傳送系統帳號名稱供來源紀錄與黑名單檢查 |
| 100 | `MSG_CHECK_VERSION` | Pre-Auth | `{"version": str, "build": str}` | Report client version (`"200"`) and Git build hash / 回報客戶端版本與建置雜湊（伺服器要求 `>= "093"`） |
| 101 | `MSG_LOGIN` | Pre-Auth (`login==1`) | `{"name": str}` | Submit player nickname for login or registration / 傳送玩家暱稱以進行登入或註冊查詢 |
| 102 | `MSG_CHECK_PASSWORD` | Pre-Auth (`login==1`) | `{"password": str}` | Authenticate existing account password / 驗證既有帳號密碼（支援 SHA-512 與舊版 DES） |
| 103 | `MSG_CREATE_ACCOUNT` | Pre-Auth (`login==1`) | `{"password": str}` | Register new account with initial `40000` money / 建立新帳號並配置初始賭幣 `40000` |
| 104 | `MSG_CHANGE_PASSWORD` | Auth (`login==2`) | `{"new_password": str}` | Change password (`/PASSWD`), re-hashed with SHA-512 / 修改登入密碼並重新以 SHA-512 雜湊儲存 |
| 105 | `MSG_KILL_DUPLICATE` | Pre-Auth (`login==3`) | *(none)* | Disconnect existing duplicate session and complete login / 強制踢除重複登入的舊連線並完成登入 |
| 2 | `MSG_LIST_PLAYERS` | Auth | *(none)* | List all authenticated online users (`/PLAYER`, `/P`, `/LIST`) / 列出所有線上使用者 |
| 3 | `MSG_LIST_TABLES` | Auth | *(none)* | List all active tables (`/TABLE`, `/T`) / 列出目前所有牌桌 |
| 4 | `MSG_SET_NOTE` | Auth | `{"note": str}` | Set table note shown in table listings (`/NOTE`) / 設定個人／牌桌附註 |
| 5 | `MSG_USER_INFO` | Auth | `{"name": str}` | Query player stats, money, and ranking (`/STAT`) / 查詢玩家金額、局數與排名（需滿 16 局） |
| 6 | `MSG_WHO_IN_TABLE` | Auth | `{"table_leader": str}` | List members seated at a specific table (`/WHO`, `/W`) / 查詢指定牌桌內的成員名單 |
| 7 | `MSG_BROADCAST` | Auth (GM) | `{"msg": str}` | Broadcast announcement to all online users (`/BROADCAST`) / 管理員全站廣播訊息 |
| 8 | `MSG_INVITE` | Auth | `{"name": str}` | Invite an online player to current table (`/INVITE`) / 邀請線上玩家加入目前牌桌 |
| 9 | `MSG_SEND_MESSAGE` | Auth | `{"to": str, "msg": str}` | Send a private message (`/MSG`) / 傳送私訊給指定線上使用者 |
| 10 | `MSG_LURKER_LIST` | Auth | *(none)* | List idle players in the lobby (`/LURKER`) / 列出大廳中尚未入桌的閒置使用者 |
| 11 | `MSG_JOIN_TABLE` | Auth | `{"table_leader": str}` | Request to join a table (`/JOIN`, `/J`); requires `money > 0` / 申請加入指定桌長之牌桌（需賭幣大於 0） |
| 12 | `MSG_OPEN_TABLE` | Auth | `{"port": int}` | Register newly opened P2P table port with GPS (`WAITING`) / 向 GPS 登記開桌監聽埠並切換工作階段為 `WAITING` |
| 13 | `MSG_LIST_TABLES_FREE` | Auth | *(none)* | List tables with fewer than 4 players (`/FREE`) / 列出目前人數未滿的牌桌 |
| 14 | `MSG_CHECK_OPEN` | Auth | *(none)* | Verify eligibility (funds `> 0`) before opening a table (`/SERV`, `/S`) / 檢查是否符合開桌資格 |
| 15 | `MSG_GAME_START_REQ` | Auth | *(none)* | Table host requests a new `match_id` and transitions all table members' MongoDB sessions to `PLAYING` / 桌長請求開局 `match_id` 並將全桌工作階段更新為 `PLAYING` |
| 20 | `MSG_WIN_GAME` | Auth (Host) | `{"winner_id": int, "money": num}` | Host reports post-round updated money & increments `game_count` for each player / 桌長回報結算後賭幣金額並累加已玩局數 |
| 21 | `MSG_FIND_USER` | Auth | `{"name": str}` | Locate online user status or last login time (`/FIND`) / 查詢玩家所在牌桌狀態或上次上線時間 |
| 200 | `MSG_LEAVE` | Pre-Auth / Auth | *(none)* | Disconnect from GPS server and destroy session (`/QUIT`, `/EXIT`) / 離開遊戲並清除線上工作階段 |
| 201 | `MSG_STATUS` | Auth | *(none)* | Request refreshed lobby stats, welcome state, and money sync / 重新查詢上線人數、個人狀態與金額同步 |
| 202 | `MSG_KICK_USER` | Auth (GM) | `{"name": str}` | Kick a user from the GPS server (`/KILL`) / 管理員強制踢除指定線上使用者 |
| 205 | `MSG_LEAVE_TABLE_GPS` | Auth | *(none)* | Notify GPS of leaving/closing table (resets sessions to `LOBBY`) / 通知 GPS 離開或關閉牌桌並恢復大廳狀態 |
| 500 | `MSG_SHUTDOWN` | Auth (GM) | *(none)* | Gracefully shut down GPS server and purge server sessions (`/SHUTDOWN`) / 管理員優雅關閉伺服器並清除本機工作階段 |
| 900 | `MSG_GAME_RECORD` | Auth | *(flat record object)* | Report round settlement record (stored in MongoDB `logs` with `level: "game_record"`) / 回報對局結算紀錄（寫入 `logs` 集合，等級 `game_record`） |
| 901 | `MSG_LOG_TRACE` | Auth | *(trace log object)* | Persist per-move `game_trace` or AI `ai_trace` telemetry into MongoDB `logs` / 回報每手牌局軌跡（`game_trace`）與 AI 請求紀錄（`ai_trace`） |

---

## 4. GPS Server -> Client Messages (GPS 伺服器 -> 客戶端)

| ID | Macro (`protocol_def.h`) | JSON `data` Fields | Description (EN / 繁體中文說明) |
| :--- | :--- | :--- | :--- |
| 2 | `MSG_LOGIN_OK` | *(none)* | Account found; prompt client for password (`102`) / 帳號存在，請客戶端輸入密碼驗證 |
| 3 | `MSG_WELCOME` | *(none)* | Login completed; enter lobby (`TALK_MODE`) / 完成登入程序並進入大廳 |
| 4 | `MSG_PASSWORD_FAIL` | *(none)* | Incorrect password (client exits after 3 attempts) / 密碼驗證失敗（錯誤 3 次自動離開） |
| 5 | `MSG_NEW_USER` | *(none)* | Account not found; prompt client to register (`103`) / 新使用者，請確認是否建立新帳號 |
| 6 | `MSG_DUPLICATE_LOGIN` | *(none)* | Account already online; prompt to kill old session (`105`) / 重複登入警告，詢問是否踢除舊連線 |
| 10 | `MSG_VERSION_ERROR` | *(none)* | Client version `< "093"`; client disconnects / 客戶端版本過舊，拒絕登入 |
| 11 | `MSG_JOIN_INFO` | `{"status": 0, "ip": str, "port": int}` or `{"status": 1}` | Join lookup result: `0` = connect to host IP/port; `1` = table not found (full table sends `101` text) / 入桌查詢結果：`0` 附帶桌長 IP/Port，`1` 查無此桌 |
| 12 | `MSG_OPEN_OK` | *(none)* | Approved to open table; client binds P2P port and sends `12` (`MSG_OPEN_TABLE`) / 核准開桌，請客戶端建立牌桌監聽 Socket |
| 15 | `MSG_GAME_START_REQ` | `{"match_id": str}` | Returns generated 12-hex-char `match_id` to host / 回傳新產生的 12 碼十六進位對局編號 `match_id` 予桌長 |
| 101 | `MSG_TEXT_MESSAGE` | `{"text": str}` | System text, news, query tables, broadcasts, private messages / 一般系統文字、公告、查詢結果、廣播與私訊 |
| 120 | `MSG_UPDATE_MONEY` | `{"user_id": int, "money": num}` | Sync player's DB `user_id` and `money` (also sent to host before `211`) / 同步玩家帳號編號與最新賭幣金額 |
| 200 | `MSG_LEAVE` *(Kick)* | *(none)* | Shares ID `200`; notifies client it was kicked and must disconnect / 與 `MSG_LEAVE` 共用代碼，通知客戶端已被踢除 |
| 211 | `MSG_JOIN_NOTIFY` | `{"name": str}` | Notifies table host that `<name>` is connecting to the P2P table socket / 通知桌長有新玩家即將連線入桌 |

---

## 5. Client <-> Table Server (P2P) Commands (客戶端 <-> 牌桌伺服器)

One client acts as the **Table Host** (Table Server, `player[1]`, default P2P listen port starting at `15555`), while the remaining players connect directly to it over TCP using the same NUL-terminated JSON protocol.

由開桌玩家擔任 **牌桌伺服器（桌長）**（`player[1]`，預設自 `15555` 埠開始監聽），其餘玩家直接透過 TCP 連線至桌長，並使用相同的 `\0` 結尾 JSON 封包協定進行牌局同步。

| ID | Macro (`protocol_def.h`) | Direction | JSON `data` Fields | Description (EN / 繁體中文說明) |
| :--- | :--- | :--- | :--- | :--- |
| 101 | `MSG_TEXT_MESSAGE` | Both | `{"text": str}` | Table system text or forwarded chat message / 牌桌系統通知或轉發文字訊息 |
| 102 | `MSG_ACTION_CHAT` | Both | `{"text": str}` | Player table chat (`<name> msg`) / 牌桌內玩家聊天訊息 |
| 130 | `MSG_AI_MODE` | Both | `{"sit": int, "enabled": 0\|1}` | Sync AI autopilot toggle (`0`=off, `1`=on) for `(AI)` badge / 同步指定座位的 AI 代打狀態（`0` 關閉、`1` 開啟） |
| 199 | `MSG_LEADER_LEAVE` | Host -> Peer | *(none)* | Table host closed the table / 桌長已離開並解散牌桌 |
| 200 | `MSG_LEAVE` | Both | *(none)* | Peer leaves table, or host kicks peer (`/KICK`) / 玩家離開牌桌，或桌長將玩家踢出牌桌 |
| 201 | `MSG_NEW_COMER_INFO` | Host -> Peer | `{"user_id": int, "sit": int, "count": int, "name": str}` | Broadcast newly joined player info and table count / 廣播新進玩家座位與目前桌內人數 |
| 202 | `MSG_UPDATE_MONEY_P2P` | Host -> Peer | `{"user_id": int, "money": num, "db_id": int}` | Sync player's money and GPS DB ID across the table / 同步桌內玩家的賭幣金額與資料庫 ID |
| 203 | `MSG_OTHER_INFO` | Host -> Peer | `{"user_id": int, "sit": int, "name": str}` | Sync existing seated players to a newcomer / 同步既有玩家基本資料給新進玩家 |
| 204 | `MSG_TABLE_INFO` | Host -> Peer | `{"table": [int, int, int, int]}` | Sync 4-seat player index mapping / 同步四家座位分配表 |
| 205 | `MSG_MY_INFO` | Host -> Peer | `{"user_id": int, "sit": int, "name": str}` | Confirm newcomer's own table index and seat (`1..4`) / 通知新進玩家自身的桌內編號與座位 |
| 206 | `MSG_PLAYER_LEAVE` | Host -> Peer | `{"user_id": int, "count": int}` | Notify remaining peers that a player left / 通知其餘玩家有人離開牌桌及剩餘人數 |
| 290 | `MSG_NEW_ROUND` | Both | *(none)* | Start next round (`/NEW` or after end-of-round confirmation) / 開始新的一局 |
| 300 | `MSG_INIT_SCREEN` | Host -> Peer | *(none)* | Switch client UI to playing table screen / 切換至對局牌桌畫面並初始化狀態 |
| 301 | `MSG_CHANGE_CARD` | Host -> Peer | `{"pos": int, "card": int}` | Replace a hand slot tile during opening flower replacement / 開局補花階段替換指定位置手牌 |
| 302 | `MSG_DEAL_CARDS` | Host -> Peer | `{"cards": [int x 16]}` | Deal 16 initial Taiwan Mahjong tiles / 發送 16 張起手牌 |
| 303 | `MSG_CAN_GET` | Host -> Peer | *(none)* | Prompt active player to draw a tile / 通知輪到的玩家可以摸牌 |
| 304 | `MSG_GET_CARD` | Host -> Peer | `{"card": int}` | Deliver drawn tile (or dealer's 17th opening tile) / 傳送摸進的新牌（或莊家第 17 張開門牌） |
| 305 | `MSG_CARD_OWNER` | Host -> Peer | `{"sit": int}` | Broadcast seat (`1..4`) currently holding the active tile / 廣播目前持牌者座位 |
| 306 | `MSG_CARD_POINT` | Host -> Peer | `{"count": int}` | Update wall draw index (`remaining = 144 - count - 16`) / 同步牌山摸牌指標（更新剩餘牌數） |
| 308 | `MSG_SORT_CARD` | Host -> Peer | `{"mode": 0\|1}` | Sort hand (`0` = 16 tiles, `1` = 17 tiles including drawn tile) / 通知客戶端理牌 |
| 310 | `MSG_PLAYER_POINTER` | Host -> Peer | `{"sit": int}` | Update active turn pointer indicator (`1..4`) / 更新目前輪到出牌的玩家指針 |
| 312 | `MSG_TIME` | Host -> Peer | `{"sit": int, "time": float}` | Update seat's cumulative thinking time in seconds / 更新指定座位的累計思考時間 |
| 313 | `MSG_REQUEST_CARD` | Peer -> Host | *(none)* | Request the host to draw and send the next tile / 向桌長請求摸取下一張牌 |
| 314 | `MSG_SHOW_NEW_CARD` | Host -> Peer | `{"sit": int, "mode": int}` | Update opponent new-card UI (`1`=wait, `2`=back, `3`=clear, `4`=reveal) / 更新他家摸牌／蓋牌／亮牌顯示狀態 |
| 315 | `MSG_FINISH` | Peer -> Host | *(none)* | Action completion marker / 動作完成標記 |
| 320 | `MSG_MATCH_ID` | Host -> Peer | `{"match_id": str}` | Distribute GPS-generated `match_id` and reset `move_serial = 0` / 廣播本局對局編號 `match_id` 並重設手數計數 |
| 330 | `MSG_SEA_BOTTOM` | Host -> Peer | *(none)* | Declare wall exhausted draw (海 底 流 局) / 廣播海底流局 |
| 401 | `MSG_THROW_CARD` | Peer -> Host | `{"card": int}` | Discard a tile from hand / 玩家打出一張牌 |
| 402 | `MSG_CARD_THROWN` | Host -> Peer | `{"user_id": int, "card": int}` | Broadcast a player's discarded tile to the table / 廣播某玩家打出的牌至全桌牌河 |
| 450 | `MSG_WAIT_HIT` | Peer -> Host | *(none)* | Acknowledge end-of-round settlement prompt to proceed / 結算畫面按鍵確認，準備開始下一局 |
| 501 | `MSG_CHECK_CARD` | Host -> Peer | `{"eat": int, "pong": int, "kang": int, "win": int}` | Prompt player with flat integer claim/self-draw flags (`0`/`1`, `kang=2` for add-kang) / 通知玩家可執行的吃、碰、槓、胡旗標 |
| 510 | `MSG_CHECK_RESULT` | Peer -> Host | `{"action": int}` | Reply with chosen action (`0`=Pass, `2`=Pong, `3`=Kang, `4`=Win, `5`=Ting, `7`/`8`/`9`=Eat) / 回覆吃、碰、槓、胡或過水決定 |
| 515 | `MSG_NEXT_REQUEST` | Peer -> Host | *(none)* | Request turn pointer sync to this player / 請求更新輪轉指針 |
| 518 | `MSG_WIND_INFO` | Host -> Peer | `{"winds": [int x 4]}` | Broadcast seat door winds (`1`=East, `2`=South, `3`=West, `4`=North) / 廣播四家門風配置 |
| 520 | `MSG_EPK` | Host -> Peer | `{"card": int}` | Instruct winning claimant to execute meld (`card` carries `epk_type`: `2`, `3`, `7`–`9`, `11`, `12`) / 通知優先權勝出玩家執行吃、碰或槓動作 |
| 521 | `MSG_POOL_INFO` | Host -> Peer | `{"pool": [[int x 16] x 4]}` | Reveal all four players' hands at win or draw / 結算或流局時公開四家完整手牌 |
| 522 | `MSG_MAKE` | Host -> Peer | `{"user_id": int, "type": int}` | Broadcast win (`user_id` = winner seat `1..4`, `type` = winning tile ID) / 廣播胡牌結果（含胡牌座位與胡牌張） |
| 525 | `MSG_FLOWER` | Both | `{"sit": int, "card": int}` *(opening adds `"pos": int`)* | Broadcast flower tile (`51`–`58`) replacement during opening or play / 廣播開局或行牌階段補花資訊 |
| 530 | `MSG_SHOW_EPK` | Both | `{"sit": int, "type": int, "cards": [c1, c2, c3]}` | Broadcast exposed meld (`sit` carries `player[]` index `my_id`) / 廣播吃、碰、槓副露牌面以更新全桌畫面 |

---

## 6. Architecture Notes (系統架構附註)

*   **Hybrid Architecture (混合架構):**
    *   **GPS Server (`mjgps`):** Handles authentication, lobby chat/queries, matchmaking, MongoDB account/session state, and telemetry persistence (`900`, `901`).
        負責帳號驗證、大廳查詢、配對開桌、MongoDB 帳號／工作階段管理，以及對局與 AI 日誌寫入。
    *   **Table Server (P2P Host):** The player who runs `/SERV` hosts the TCP game room (`DEFAULT_SERV_PORT = 15555`), deals tiles, adjudicates claim priority (`Win > Kang > Pong > Eat`), and reports final scores (`20`, `900`) to `mjgps`.
        執行 `/SERV` 的玩家兼任牌桌主機（預設自 `15555` 埠起），負責發牌、裁決優先權（胡 > 槓 > 碰 > 吃）並向 `mjgps` 回報結算與紀錄。
