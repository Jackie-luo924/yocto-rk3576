/*
 * agent.c - 全局状态与上下文管理
 */
#define _GNU_SOURCE
#include "agent.h"

#include <stdio.h>
#include <string.h>

va_agent g_agent;

const char *va_state_name(va_state st)
{
    switch (st) {
    case VA_STATE_IDLE:        return "IDLE";
    case VA_STATE_WAKING:      return "WAKING";
    case VA_STATE_LISTENING:   return "LISTENING";
    case VA_STATE_RECOGNIZING: return "RECOGNIZING";
    case VA_STATE_THINKING:    return "THINKING";
    case VA_STATE_SPEAKING:    return "SPEAKING";
    case VA_STATE_DEGRADED:    return "DEGRADED";
    default:                   return "UNKNOWN";
    }
}

void va_set_state(va_agent *a, va_state st)
{
    pthread_mutex_lock(&a->lock);
    va_state old = a->state;
    if (old == st) {
        pthread_mutex_unlock(&a->lock);
        return;
    }
    a->state = st;
    a->state_since_ms = va_now_ms();
    pthread_mutex_unlock(&a->lock);

    LOGI("状态: %s -> %s", va_state_name(old), va_state_name(st));
}

va_state va_get_state(va_agent *a)
{
    pthread_mutex_lock(&a->lock);
    va_state st = a->state;
    pthread_mutex_unlock(&a->lock);
    return st;
}

void va_ctx_add(va_agent *a, const char *role, const char *content)
{
    if (!a || !role || !content) return;

    pthread_mutex_lock(&a->lock);
    int idx;
    if (a->ctx_count < VA_CTX_MAX) {
        idx = (a->ctx_head + a->ctx_count) % VA_CTX_MAX;
        a->ctx_count++;
    } else {
        idx = a->ctx_head;
        a->ctx_head = (a->ctx_head + 1) % VA_CTX_MAX;
    }
    snprintf(a->ctx[idx].role, sizeof(a->ctx[idx].role), "%s", role);
    snprintf(a->ctx[idx].content, sizeof(a->ctx[idx].content), "%s", content);
    pthread_mutex_unlock(&a->lock);
}

static void json_escape(char *dst, size_t cap, const char *src)
{
    size_t o = strlen(dst);
    for (const char *p = src; *p && o + 2 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            dst[o++] = '\\';
            dst[o++] = (char)c;
        } else if (c == '\n') {
            dst[o++] = '\\';
            dst[o++] = 'n';
        } else if (c < 0x20) {
            continue;
        } else {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';
}

int va_ctx_build_json(va_agent *a, char *out, size_t cap)
{
    if (!a || !out || cap == 0) return -1;

    size_t used = 0;
    out[0] = '\0';

    pthread_mutex_lock(&a->lock);
    for (int i = 0; i < a->ctx_count; i++) {
        int idx = (a->ctx_head + i) % VA_CTX_MAX;
        char content[VA_TEXT_MAX * 2];
        content[0] = '\0';
        json_escape(content, sizeof(content), a->ctx[idx].content);

        int n = snprintf(out + used, cap - used,
                         "%s{\"role\":\"%s\",\"content\":\"%s\"}",
                         i ? "," : "", a->ctx[idx].role, content);
        if (n < 0 || (size_t)n >= cap - used) break;
        used += (size_t)n;
    }
    pthread_mutex_unlock(&a->lock);
    return 0;
}
