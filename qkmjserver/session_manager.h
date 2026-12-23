#ifndef SESSION_MANAGER_H
#define SESSION_MANAGER_H

#include <stdbool.h>
#include <time.h>

/* 工作階段狀態常數 */
#define SESSION_STATUS_LOBBY "LOBBY"
#define SESSION_STATUS_WAITING "WAITING"
#define SESSION_STATUS_PLAYING "PLAYING"

/* 初始化工作階段管理員（如確認資料庫索引存在） */
bool session_mgmt_init(void);

/* 清理工作階段管理員資源 */
void session_mgmt_cleanup(void);

/* 建立或更新線上玩家登入工作階段（Upsert） */
bool session_create(const char* username, const char* server_id,
                    const char* ip, long money);

/* 移除單一玩家的工作階段（登出或斷線） */
bool session_destroy(const char* username);

/* 批量清除指定伺服器執行個體的所有工作階段（啟動清理或關機使用） */
bool session_destroy_by_server(const char* server_id);

/* 更新玩家心跳與最後活躍時間 */
bool session_heartbeat(const char* username);

/* 更新玩家目前所處狀態與牌桌桌長（大廳時 table_leader 傳入 NULL） */
bool session_update_status(const char* username, const char* status,
                           const char* table_leader);

/* 檢查指定玩家目前是否處於線上狀態 */
bool session_is_online(const char* username);

#endif  /* SESSION_MANAGER_H */
