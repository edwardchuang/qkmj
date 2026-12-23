#ifndef QKMJ_COMMON_PROTOCOL_H_
#define QKMJ_COMMON_PROTOCOL_H_

#include "qkmj_cjson.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 傳送指定訊息代碼與資料內容的 JSON 封包（以 '\0' 結尾）。
 * 封包格式：{"id": msg_id, "data": data}
 *
 * @param fd 目標 socket 檔案描述子（必須 >= 0）。
 * @param msg_id 指令代碼（定義於 protocol_def.h）。
 * @param data 封包資料的 cJSON 物件。
 *             注意：本函式將接管 data 的記憶體所有權，不論成功或失敗
 *             皆會負責釋放，呼叫端不可再次釋放。若無附加資料請傳入 NULL。
 * @return 成功回傳 1，失敗或逾時回傳 0。
 */
int send_json(int fd, int msg_id, cJSON* data);

/*
 * 接收以 '\0' 結尾的 JSON 封包並解析出指令代碼與資料內容。
 * 內建整體接收逾時保護，避免慢速連線（slowloris）阻塞伺服器。
 *
 * @param fd 來源 socket 檔案描述子（必須 >= 0）。
 * @param msg_id 用以存放解析後指令代碼的指標（不可為 NULL）。
 * @param data 用以存放 "data" cJSON 物件指標的位址（不可為 NULL）。
 *             注意：呼叫端將接管回傳之 *data 的記憶體所有權，使用完畢後
 *             必須呼叫 cJSON_Delete(*data) 釋放；若封包無 data 欄位或
 *             接收失敗，*data 將設為 NULL。
 * @return 成功回傳 1，失敗、逾時或連線中斷回傳 0。
 */
int recv_json(int fd, int* msg_id, cJSON** data);

#ifdef __cplusplus
}
#endif

#endif  /* QKMJ_COMMON_PROTOCOL_H_ */
