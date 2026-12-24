/*
 * AI 連線測試工具（共用 tests/mock_qkmj.c 模擬全域變數與 ncurses 介面）
 */
#include <stdio.h>
#include <stdlib.h>

#include "ai_client.h"
#include "qkmj.h"

int main(void) {
  snprintf((char *)my_name, sizeof(my_name), "TestUser");

  printf("Starting connection test...\n");
  ai_init();
  ai_set_enabled(1);  /* 應觸發 AI Session 註冊 */

  printf("Requesting decision...\n");
  ai_decision_t dec = ai_get_decision(AI_PHASE_DISCARD, 11, 0);

  printf("Decision action: %d\n", dec.action);
  ai_cleanup();
  return 0;
}
