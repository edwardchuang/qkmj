#ifndef QKMJ_COMMON_QKMJ_CJSON_H_
#define QKMJ_COMMON_QKMJ_CJSON_H_

/* 跨平台 cJSON 標頭檔引入包裝 */
#ifdef HAVE_CJSON_CJSON_H
#include <cjson/cJSON.h>
#elif defined(HAVE_CJSON_H)
#include <cJSON.h>
#else
#if defined(__has_include)
#if __has_include(<cJSON.h>)
#include <cJSON.h>
#elif __has_include(<cjson/cJSON.h>)
#include <cjson/cJSON.h>
#else
#include <cJSON.h>
#endif
#else
#include <cJSON.h>
#endif
#endif

#endif  /* QKMJ_COMMON_QKMJ_CJSON_H_ */
