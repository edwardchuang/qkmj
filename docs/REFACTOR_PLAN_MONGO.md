# Refactoring Plan: Migrating `qkmjserver` to MongoDB-Backed State & Sessions

## Objective

Migrate `qkmjserver` (`mjgps` and `mjrec`) from legacy flat-file/in-memory state to a clean, MongoDB-backed persistence and session architecture. Using a single MongoDB data store (`qkmj` database) for accounts, active sessions, announcements, and gameplay telemetry improves observability, crash recovery, and readiness for future horizontal scaling.

---

## 1. Architecture Overview

### Hybrid Architecture (Current Production State)
*   **Local Socket & Connection Table (`player[MAX_PLAYER]`):** Continues to manage live TCP descriptors (`poll()` in `mjgps.c`), non-blocking buffers, and single-instance table index pointers.
*   **Stateless User Repository (`user_repo.c/.h`):** Encapsulates all CRUD, sequence ID (`counters`), and ranking queries against `qkmj.users` using explicit `struct player_record*` parameters (eliminating global mutable record state).
*   **Session Abstraction Layer (`session_manager.c/.h`):** Synchronizes every online player's lifecycle (`LOBBY` -> `WAITING` -> `PLAYING` -> `LOBBY`, heartbeats, and crash/shutdown cleanup) into `qkmj.active_sessions`.

---

## 2. MongoDB Data Schema (`qkmj` Database)

### 2.1 Active Sessions (`active_sessions`)
**Query Key:** `username` (upserted per player)

| Field | Type | Description |
| :--- | :--- | :--- |
| `username` | String | Unique player nickname |
| `server_id` | String | Per-process server instance ID (`<hostname>:<pid>`) |
| `status` | String | `LOBBY`, `WAITING`, or `PLAYING` |
| `current_table` | String / Null | Table leader's username (`null` when in `LOBBY`) |
| `money` | Int64 | Cached player balance at login |
| `ip` | String | Client IPv4 address |
| `login_time` | Date | Session start timestamp (UTC epoch ms) |
| `last_active` | Date | Last status transition or 30s-throttled heartbeat |

### 2.2 Users (`users`) & Counters (`counters`)
*   `users`: Stores `user_id` (Int64), `name`, `password` (SHA-512 `$6$` or legacy DES `crypt()` hash), `money`, `level`, `login_count`, `game_count`, `regist_time`, `last_login_time`, `last_login_from`.
*   `counters`: Stores `{ "_id": "userid", "seq": <Int64> }` atomically incremented via `mongo_get_next_sequence()`.

### 2.3 Active Tables (`active_tables`) *(Phase 3 — Future Work)*
**Query Key:** `leader`

| Field | Type | Description |
| :--- | :--- | :--- |
| `leader` | String | Table host username |
| `host_ip` | String | Reachable P2P host IP |
| `port` | Int32 | P2P table server port |
| `players` | Array\<String\> | List of seated player usernames |
| `note` | String | Table note |

---

## 3. Implementation Roadmap & Status

### Phase 1: Session Management Abstraction Layer — **Completed**
*   Defined `qkmjserver/session_manager.h` (`SESSION_STATUS_LOBBY`, `SESSION_STATUS_WAITING`, `SESSION_STATUS_PLAYING`) and implemented `qkmjserver/session_manager.c`:
    *   `session_create()` (upsert on `username`)
    *   `session_destroy()` (single player logout/disconnect)
    *   `session_destroy_by_server()` (bulk cleanup via `mongo_delete_many()`)
    *   `session_heartbeat()` (updates `last_active`)
    *   `session_update_status()` (updates `status`, `current_table`, and `last_active`)
    *   `session_is_online()`
*   Wired into `CMakeLists.txt` and covered by `SessionManagerTest` (`tests/test_session_manager.cpp`, including `DestroyByServer`).

### Phase 2: Stateless Repository, Session Lifecycle Integration & MongoDB Hardening — **Completed**
*   **Stateless User CRUD (`qkmjserver/user_repo.c/.h`):** Replaced shared global record buffers in `mjgps.c` and `mjrec.c` with explicit `user_repo_find_by_name()`, `user_repo_find_by_id()`, `user_repo_save()`, `user_repo_delete()`, `user_repo_next_id()`, `user_repo_count_all()`, `user_repo_count_ranked()`, and `user_repo_find_cursor()`.
*   **Per-Process `server_id` (`mjgps.c:init_server_id()`):** Generates `<hostname>:<pid>` so multiple server processes or restarted containers track ownership cleanly.
*   **Startup & Shutdown Cleanup (`session_destroy_by_server()`):** Invoked at `mjgps` startup (clearing stale records after crashes or PID reuse) and in `shutdown_server()`.
*   **Full Table Status Transitions (`mjgps.c`):**
    *   Login (`welcome_user()`): `session_create()` -> `LOBBY`.
    *   Open table (`MSG_OPEN_TABLE`) & Join table (`MSG_JOIN_TABLE`): `session_update_status()` -> `WAITING` with `current_table = <leader>`.
    *   Game start (`MSG_GAME_START_REQ`): transitions table host and all joined members -> `PLAYING`.
    *   Leave/close table (`MSG_LEAVE_TABLE_GPS`, `release_table_members()`): restores host and members -> `LOBBY` with `current_table = null`.
    *   Disconnect / kick (`close_connection()`): calls `session_destroy()`.
*   **30-Second Throttled Heartbeat:** `dispatch_player_command()` updates `session_heartbeat()` at most once every `30` seconds (`SESSION_HEARTBEAT_INTERVAL_SEC = 30`) per authenticated player, preventing excessive MongoDB write amplification.
*   **Announcement Sorting (`print_news()`):** Uses `mongo_find_documents_with_opts()` sorted by `{"date": -1}` so the latest announcements appear first.
*   **Non-TLS Auto-Detect Fix & Timeouts (`qkmjserver/mongo.c`):**
    *   `mongo_connect()` sets `tlsCAFile` (via `SSL_CERT_FILE` or system CA paths) **only** when TLS is actually enabled (`mongoc_uri_get_tls(uri)` or `mongodb+srv://` without explicit `tls=false`/`ssl=false`), preventing local plaintext `mongodb://localhost:27017` URIs from breaking.
    *   Enforces 2000 ms `socketTimeoutMS`, `connectTimeoutMS`, and `serverSelectionTimeoutMS` so database hiccups cannot stall the `poll()` loop indefinitely.

### Phase 3: Multi-Instance Horizontal Scaling (`active_tables`) — **Future Work**
*   **Shared Table Registry (`active_tables`):** Persist open tables, host IP/port, notes, and seated members to MongoDB so `MSG_LIST_TABLES`, `MSG_LIST_TABLES_FREE`, `MSG_WHO_IN_TABLE`, and `MSG_JOIN_TABLE` work transparently across multiple `mjgps` instances.
*   **Cross-Instance Social Messaging:** Route `MSG_SEND_MESSAGE`, `MSG_INVITE`, `MSG_BROADCAST`, and `MSG_FIND_USER` across server instances (e.g., via MongoDB change streams or pub/sub).
*   **Automatic Stale-Session Expiration:** Add a MongoDB TTL index on `active_sessions.last_active` and unique index on `active_sessions.username` inside `session_mgmt_init()` to guarantee cleanup even after abrupt host power loss.
