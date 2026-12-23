#ifndef MISC_H
#define MISC_H

#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif

extern float thinktime();
void send_game_log(const char *action, int card, cJSON *extra);
void broadcast_game_result(int winner_sit, int loser_sit, const char* tai_str, long* money_diff);

#endif /* MISC_H */