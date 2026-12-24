# Protocol Mapping & JSON Schema Reference

This document is the single-source-of-truth schema reference for QKMJ's NUL-terminated JSON protocol, verified directly against `common/protocol_def.h`, `common/protocol.c`, `qkmjserver/mjgps.c`, and `qkmjclient/*.c`.

## Framing Specification (`common/protocol.c`)

*   **Wire Format:** `{"id":<int>,"data":<json>}\0` (or `{"id":<int>}\0` when `data == NULL`).
*   **Max Packet Size:** `MAX_JSON_PACKET_SIZE = 65536` bytes including the trailing `\0` terminator (max 65,535 bytes serialized JSON).
*   **Timeouts:** `SEND_TIMEOUT_MS = 2000` ms, `RECV_TIMEOUT_MS = 5000` ms via POSIX `poll()` + `CLOCK_MONOTONIC`.

---

## 1. Client -> GPS Server (`mjgps`)

| ID | Macro | Legacy Format | Current JSON Format | Notes |
| :--- | :--- | :--- | :--- | :--- |
| 99 | `MSG_GET_USERNAME` | `099<username>` | `{"id": 99, "data": {"username": "alice"}}` | Pre-auth allowed |
| 100 | `MSG_CHECK_VERSION` | `100<version>` | `{"id": 100, "data": {"version": "200", "build": "f70eb5b"}}` | Pre-auth allowed; server validates `version >= "093"` |
| 101 | `MSG_LOGIN` | `101<name>` | `{"id": 101, "data": {"name": "Alice"}}` | Pre-auth (`login == 1`) only |
| 102 | `MSG_CHECK_PASSWORD` | `102<password>` | `{"id": 102, "data": {"password": "..."}}` | Pre-auth (`login == 1`) only |
| 103 | `MSG_CREATE_ACCOUNT` | `103<password>` | `{"id": 103, "data": {"password": "..."}}` | Pre-auth (`login == 1`) only; rejects existing accounts |
| 104 | `MSG_CHANGE_PASSWORD` | `104<new_password>` | `{"id": 104, "data": {"new_password": "..."}}` | Authenticated (`login == 2`) only |
| 105 | `MSG_KILL_DUPLICATE` | `105` | `{"id": 105}` | Pre-auth (`login == 3` after `MSG_DUPLICATE_LOGIN`) |
| 2 | `MSG_LIST_PLAYERS` | `002` | `{"id": 2}` | Authenticated |
| 3 | `MSG_LIST_TABLES` | `003` | `{"id": 3}` | Authenticated |
| 4 | `MSG_SET_NOTE` | `004<note>` | `{"id": 4, "data": {"note": "..."}}` | Authenticated |
| 5 | `MSG_USER_INFO` | `005<name>` | `{"id": 5, "data": {"name": "Alice"}}` | Authenticated |
| 6 | `MSG_WHO_IN_TABLE` | `006<leader>` | `{"id": 6, "data": {"table_leader": "Alice"}}` | Authenticated |
| 7 | `MSG_BROADCAST` | `007<msg>` | `{"id": 7, "data": {"msg": "..."}}` | Authenticated + GM (`mjgps`) only |
| 8 | `MSG_INVITE` | `008<name>` | `{"id": 8, "data": {"name": "Bob"}}` | Authenticated |
| 9 | `MSG_SEND_MESSAGE` | `009<name msg>` | `{"id": 9, "data": {"to": "Bob", "msg": "hi"}}` | Authenticated |
| 10 | `MSG_LURKER_LIST` | `010` | `{"id": 10}` | Authenticated |
| 11 | `MSG_JOIN_TABLE` | `011<leader>` | `{"id": 11, "data": {"table_leader": "Alice"}}` | Authenticated; checks `money > 0`, sets session `WAITING` |
| 12 | `MSG_OPEN_TABLE` | `012<port>` | `{"id": 12, "data": {"port": 15555}}` | Authenticated; sets session `WAITING` |
| 13 | `MSG_LIST_TABLES_FREE` | `013` | `{"id": 13}` | Authenticated |
| 14 | `MSG_CHECK_OPEN` | `014` | `{"id": 14}` | Authenticated; checks `money > 0`, replies `12` (`MSG_OPEN_OK`) |
| 15 | `MSG_GAME_START_REQ` | *(new)* | `{"id": 15}` | Authenticated; server replies `15` with `{"match_id": "..."}` and sets table sessions to `PLAYING` |
| 20 | `MSG_WIN_GAME` | `020<id money>` | `{"id": 20, "data": {"winner_id": 1, "money": 41100}}` | Authenticated + table host (`serv > 0`) only |
| 21 | `MSG_FIND_USER` | `021<name>` | `{"id": 21, "data": {"name": "Bob"}}` | Authenticated |
| 200 | `MSG_LEAVE` | `200` | `{"id": 200}` | Pre-auth or authenticated |
| 201 | `MSG_STATUS` | `201` | `{"id": 201}` | Authenticated |
| 202 | `MSG_KICK_USER` | `202<name>` | `{"id": 202, "data": {"name": "Bob"}}` | Authenticated + GM (`mjgps`) only |
| 205 | `MSG_LEAVE_TABLE_GPS` | `205` | `{"id": 205}` | Authenticated; resets session(s) to `LOBBY` |
| 500 | `MSG_SHUTDOWN` | `500` | `{"id": 500}` | Authenticated + GM (`mjgps`) only |
| 900 | `MSG_GAME_RECORD` | `900<json>` | `{"id": 900, "data": {<flat game record>}}` | Authenticated; flat object (see Section 4.1) |
| 901 | `MSG_LOG_TRACE` | *(new)* | `{"id": 901, "data": {<game_trace \| ai_trace>}}` | Authenticated; flat log document (see Section 4.2) |

---

## 2. GPS Server (`mjgps`) -> Client

| ID | Macro | Legacy Format | Current JSON Format | Notes |
| :--- | :--- | :--- | :--- | :--- |
| 2 | `MSG_LOGIN_OK` | `002` | `{"id": 2}` | Account exists; request password |
| 3 | `MSG_WELCOME` | `003` | `{"id": 3}` | Authentication complete |
| 4 | `MSG_PASSWORD_FAIL` | `004` | `{"id": 4}` | Invalid password |
| 5 | `MSG_NEW_USER` | `005` | `{"id": 5}` | New account confirmation |
| 6 | `MSG_DUPLICATE_LOGIN` | `006` | `{"id": 6}` | Duplicate login prompt (`login = 3`) |
| 10 | `MSG_VERSION_ERROR` | `010` | `{"id": 10}` | Client version `< "093"` |
| 11 | `MSG_JOIN_INFO` | `011<0/1/2><msg>` | `{"id": 11, "data": {"status": 0, "ip": "10.0.0.2", "port": 15555}}` | `status: 1` (no `ip`/`port`) when table not found; full table sends `101` text |
| 12 | `MSG_OPEN_OK` | `012` | `{"id": 12}` | Approved to bind P2P listen socket |
| 15 | `MSG_GAME_START_REQ` | *(new)* | `{"id": 15, "data": {"match_id": "A1B2C3D4E5F6"}}` | 12-char uppercase hex byte-reversed timestamp + salted player ID |
| 101 | `MSG_TEXT_MESSAGE` | `101<msg>` | `{"id": 101, "data": {"text": "..."}}` | System/chat/query text line |
| 120 | `MSG_UPDATE_MONEY` | `120<id money>` | `{"id": 120, "data": {"user_id": 1, "money": 40000}}` | Sync DB user ID and money |
| 200 | `MSG_LEAVE` *(Kick)* | `200` | `{"id": 200}` | Shares ID `200`; server kick disconnect |
| 211 | `MSG_JOIN_NOTIFY` | `211<name>` | `{"id": 211, "data": {"name": "Bob"}}` | Preceded by `120` (`MSG_UPDATE_MONEY`) to host |

---

## 3. Client <-> Table Server (P2P)

| ID | Macro | Legacy Format | Current JSON Format | Notes |
| :--- | :--- | :--- | :--- | :--- |
| 101 | `MSG_TEXT_MESSAGE` | `101<msg>` | `{"id": 101, "data": {"text": "..."}}` | Shares ID `101` |
| 102 | `MSG_ACTION_CHAT` | `102<msg>` | `{"id": 102, "data": {"text": "<Alice> hello"}}` | Table chat |
| 130 | `MSG_AI_MODE` | `130<sit><0/1>` | `{"id": 130, "data": {"sit": 1, "enabled": 1}}` | `enabled` is integer `0` or `1` (not boolean) |
| 199 | `MSG_LEADER_LEAVE` | `199` | `{"id": 199}` | Host closed table |
| 200 | `MSG_LEAVE` | `200` | `{"id": 200}` | Leave or kick from table |
| 201 | `MSG_NEW_COMER_INFO` | `201<id><sit><cnt><name>` | `{"id": 201, "data": {"user_id": 2, "sit": 2, "count": 2, "name": "Bob"}}` | Host -> peers |
| 202 | `MSG_UPDATE_MONEY_P2P` | `202<id><money>` | `{"id": 202, "data": {"user_id": 2, "money": 40000, "db_id": 12}}` | `user_id` = table slot, `db_id` = GPS DB ID |
| 203 | `MSG_OTHER_INFO` | `203<id><sit><name>` | `{"id": 203, "data": {"user_id": 1, "sit": 1, "name": "Alice"}}` | Existing players synced to newcomer |
| 204 | `MSG_TABLE_INFO` | `204<s1><s2><s3><s4>` | `{"id": 204, "data": {"table": [1, 2, 0, 4]}}` | 4-element array of `player[]` indices |
| 205 | `MSG_MY_INFO` | `205<id><sit>` | `{"id": 205, "data": {"user_id": 2, "sit": 2, "name": "Bob"}}` | Sent to newly joined peer |
| 206 | `MSG_PLAYER_LEAVE` | `206<id><count>` | `{"id": 206, "data": {"user_id": 2, "count": 1}}` | Broadcast on disconnect/leave |
| 290 | `MSG_NEW_ROUND` | `290` | `{"id": 290}` | Start next round |
| 300 | `MSG_INIT_SCREEN` | `300` | `{"id": 300}` | Enter playing screen |
| 301 | `MSG_CHANGE_CARD` | `301<pos><card>` | `{"id": 301, "data": {"pos": 3, "card": 15}}` | Opening flower replacement |
| 302 | `MSG_DEAL_CARDS` | `302<c1>...<c16>` | `{"id": 302, "data": {"cards": [1, 2, ..., 41]}}` | 16 initial tiles |
| 303 | `MSG_CAN_GET` | `303` | `{"id": 303}` | Turn player may draw |
| 304 | `MSG_GET_CARD` | `304<card>` | `{"id": 304, "data": {"card": 23}}` | Drawn tile |
| 305 | `MSG_CARD_OWNER` | `305<sit>` | `{"id": 305, "data": {"sit": 1}}` | Seat `1..4` |
| 306 | `MSG_CARD_POINT` | `306<count>` | `{"id": 306, "data": {"count": 65}}` | Wall pointer (`card_point`) |
| 308 | `MSG_SORT_CARD` | `308<mode>` | `{"id": 308, "data": {"mode": 0}}` | `0` = 16 tiles, `1` = 17 tiles |
| 310 | `MSG_PLAYER_POINTER` | `310<sit>` | `{"id": 310, "data": {"sit": 2}}` | Active turn seat `1..4` |
| 312 | `MSG_TIME` | `312<sit><time>` | `{"id": 312, "data": {"sit": 1, "time": 12.5}}` | Cumulative thinking time (sec) |
| 313 | `MSG_REQUEST_CARD` | `313` | `{"id": 313}` | Request tile draw |
| 314 | `MSG_SHOW_NEW_CARD` | `314<sit><mode>` | `{"id": 314, "data": {"sit": 2, "mode": 2}}` | `1`=wait, `2`=back, `3`=clear, `4`=reveal |
| 315 | `MSG_FINISH` | `315` | `{"id": 315}` | Finish marker |
| 320 | `MSG_MATCH_ID` | *(new)* | `{"id": 320, "data": {"match_id": "A1B2C3D4E5F6"}}` | Broadcast by host after GPS replies to `15` |
| 330 | `MSG_SEA_BOTTOM` | `330` | `{"id": 330}` | Wall exhausted draw |
| 401 | `MSG_THROW_CARD` | `401<card>` | `{"id": 401, "data": {"card": 23}}` | Peer -> Host discard |
| 402 | `MSG_CARD_THROWN` | `402<id><card>` | `{"id": 402, "data": {"user_id": 1, "card": 23}}` | Broadcast discard (`user_id` = `player[]` index) |
| 450 | `MSG_WAIT_HIT` | `450` | `{"id": 450}` | End-of-round confirmation |
| 501 | `MSG_CHECK_CARD` | `501<e><p><k><w>` | `{"id": 501, "data": {"eat": 0, "pong": 1, "kang": 0, "win": 0}}` | **Flat** integer fields (`0`/`1`, `kang=2` for add-kang); NOT nested under `"actions"` |
| 510 | `MSG_CHECK_RESULT` | `510<action>` | `{"id": 510, "data": {"action": 2}}` | `0`=Pass, `2`=Pong, `3`=Kang, `4`=Win, `5`=Ting, `7`/`8`/`9`=Eat |
| 515 | `MSG_NEXT_REQUEST` | `515` | `{"id": 515}` | Turn sync request |
| 518 | `MSG_WIND_INFO` | `518<w1><w2><w3><w4>` | `{"id": 518, "data": {"winds": [1, 2, 3, 4]}}` | 1-indexed seat door winds (`1..4`) |
| 520 | `MSG_EPK` | `520<type>` | `{"id": 520, "data": {"card": 2}}` | Field `"card"` carries `epk_type` (`2`, `3`, `7`–`9`, `11`, `12`) |
| 521 | `MSG_POOL_INFO` | `521<cards...>` | `{"id": 521, "data": {"pool": [[...], [...], [...], [...]]}}` | 4 arrays of 16 tile IDs (seats 1..4) |
| 522 | `MSG_MAKE` | `522<sit><card>` | `{"id": 522, "data": {"user_id": 1, "type": 23}}` | `user_id` = winning seat (`1..4`), `type` = winning tile ID |
| 525 | `MSG_FLOWER` | `525<sit><card>` | Play: `{"id": 525, "data": {"sit": 1, "card": 51}}`<br>Opening: `{"id": 525, "data": {"sit": 1, "card": 51, "pos": 3}}` | Flower tile IDs `51`–`58`; opening (`check_begin_flower`) also includes `"pos"` |
| 530 | `MSG_SHOW_EPK` | `530<id><type><c1..3>` | `{"id": 530, "data": {"sit": 2, "type": 7, "cards": [12, 11, 13]}}` | Field `"sit"` carries `player[]` index (`my_id`), `type` = EPK code |

---

## 4. Detailed Telemetry Schemas (`900` & `901`)

### 4.1 `900` `MSG_GAME_RECORD` (`qkmjclient/misc.c:broadcast_game_result`)

The client sends a **flat** record object directly as `"data"` (no extra `"record"` wrapper). On `mjgps`, `log_game_record()` persists this document into MongoDB `qkmj.logs` wrapped as `{"level": "game_record", "timestamp": <Date>, "match_id": "<match_id>", "data": <record>}`.

```json
{
  "id": 900,
  "data": {
    "winner": "Alice",
    "winer": "Alice",
    "card_owner": "Bob",
    "cards": {
      "Alice": { "ind": "1", "card": [1, 2, 3, ...], "out_card": [[11, 11, 11, 0, 0]] },
      "Bob":   { "ind": "2", "card": [5, 6, 7, ...], "out_card": [] },
      "Carol": { "ind": "3", "card": [21, 22, ...],  "out_card": [] },
      "Dave":  { "ind": "4", "card": [31, 32, ...],  "out_card": [] }
    },
    "tais": "莊家::1;;碰碰胡::4;;",
    "cont_win": 1,
    "cont_tai": 2,
    "count_win": 1,
    "count_tai": 2,
    "is_dealer": 1,
    "dealer": "Bob",
    "base_value": 500,
    "tai_value": 200,
    "moneys": [
      { "name": "Alice", "now_money": 41100, "change_money": 1100 },
      { "name": "Bob",   "now_money": 38900, "change_money": -1100 },
      { "name": "Carol", "now_money": 40000, "change_money": 0 },
      { "name": "Dave",  "now_money": 40000, "change_money": 0 }
    ],
    "time": 1700000000000,
    "match_id": "A1B2C3D4E5F6"
  }
}
```

*   **Backward Compatibility:** Both `"winner"` (canonical) and `"winer"` (legacy) are populated identically.
*   **Sea-Bottom Draw:** On draw (`winner_sit == 0`), `"winner"`, `"winer"`, and `"card_owner"` are `""`, `"is_draw": true` is included, `"tais"` is `"Draw"`, and `"dealer"` is retained.

### 4.2 `901` `MSG_LOG_TRACE` (`qkmjclient/misc.c` & `qkmjclient/ai_client.c`)

`mjgps` inserts the `"data"` object directly into MongoDB `qkmj.logs`. Two trace document shapes share ID `901`:

**A. Per-Move Game Trace (`level: "game_trace"`, from `send_game_log()`):**
```json
{
  "id": 901,
  "data": {
    "level": "game_trace",
    "match_id": "A1B2C3D4E5F6",
    "move_serial": 12,
    "user_id": "Alice",
    "sit": 1,
    "is_ai": true,
    "ai_session_id": "550e8400-e29b-41d4-a716-446655440000",
    "action": "Throw",
    "card": 41,
    "timestamp": 1700000000000,
    "state": { "cmd": "decision", "context": { "...": "..." }, "event": { "...": "..." }, "players": [], "legal_actions": {} },
    "extra": { "can_eat": true, "can_win": false }
  }
}
```
*   `action` values: `"Draw"`, `"Throw"`, `"Eat"`, `"Pong"`, `"Kang"`, `"Win"`, `"Ting"`, `"Pass"`, `"DEADLOCK_DIAG"`, `"CLIENT_STALL_DIAG"`.
*   `ai_session_id` is included only when `ai_is_enabled()` is true; `extra` is optional (populated on `"Pass"` with available options and on diagnostic events).

**B. AI Backend Trace (`level: "ai_trace"`, from `ai_send_log_to_server()`):**
```json
{
  "id": 901,
  "data": {
    "level": "ai_trace",
    "timestamp": 1700000000000,
    "session_id": "550e8400-e29b-41d4-a716-446655440000",
    "user_id": "Alice",
    "type": "decision",
    "request": { "...": "unwrapped JSON payload" },
    "response": { "...": "parsed JSON or raw string" },
    "error": "optional curl error string"
  }
}
```
*   `type` values: `"registration"` or `"decision"`.
