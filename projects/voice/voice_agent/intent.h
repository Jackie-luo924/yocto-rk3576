/*
 * intent.h - 意图解析、白名单与 Jetson 车控下发
 */
#ifndef VA_INTENT_H
#define VA_INTENT_H

#include <stddef.h>
#include "common.h"
#include "config.h"

#define VA_INTENT_MAX_SLOTS 8
#define VA_SLOT_STR 64

typedef struct {
    char  intent[64];
    char  reply[VA_TEXT_MAX];
    float confidence;
    char  trace_id[32];
    char  slots[VA_INTENT_MAX_SLOTS][2][VA_SLOT_STR];
    int   slot_count;
} va_intent;

int  va_intent_parse(const char *json, va_intent *out);
int  va_intent_whitelisted(const char *intent);
int  va_intent_is_action(const char *intent);
void va_intent_new_trace(char *out, size_t cap);

/* 返回 0 已受理（或 mock/未配置），-1 失败 */
int  va_intent_dispatch(const va_config *cfg, const va_intent *in,
                        int timeout_ms);

#endif /* VA_INTENT_H */
