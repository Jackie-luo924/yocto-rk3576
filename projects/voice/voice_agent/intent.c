/*
 * intent.c - 意图解析与车控下发
 */
#define _GNU_SOURCE
#include "intent.h"
#include "http_client.h"
#include "json_min.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int parse_string_at(const char **pp, char *out, size_t cap)
{
    const char *p = *pp;
    while (*p && *p != '"') p++;
    if (*p != '"') return -1;
    p++;

    char raw[VA_TEXT_MAX];
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < sizeof(raw)) {
        if (*p == '\\' && p[1]) {
            raw[n++] = *p++;
            raw[n++] = *p++;
        } else {
            raw[n++] = *p++;
        }
    }
    raw[n] = '\0';
    if (*p == '"') p++;
    *pp = p;

    va_json_unescape(raw, strlen(raw), out, cap);
    return 0;
}

static void parse_slots(const char *json, va_intent *out)
{
    const char *p = strstr(json, "\"slots\"");
    if (!p) return;
    p = strchr(p, ':');
    if (!p) return;
    p++;
    while (*p && *p != '{') p++;
    if (*p != '{') return;
    p++;

    while (*p && out->slot_count < VA_INTENT_MAX_SLOTS) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\r' ||
                      *p == '\n' || *p == ',')) p++;
        if (*p == '}') break;
        if (*p != '"') break;

        char key[VA_SLOT_STR];
        if (parse_string_at(&p, key, sizeof(key)) < 0) break;

        while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (*p != ':') break;
        p++;
        while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;

        char val[VA_SLOT_STR] = {0};
        if (*p == '"') {
            parse_string_at(&p, val, sizeof(val));
        } else {
            size_t n = 0;
            while (*p && *p != ',' && *p != '}' && n + 1 < sizeof(val))
                val[n++] = *p++;
            val[n] = '\0';
            va_trim(val);
        }

        snprintf(out->slots[out->slot_count][0], VA_SLOT_STR, "%s", key);
        snprintf(out->slots[out->slot_count][1], VA_SLOT_STR, "%s", val);
        out->slot_count++;
    }
}

int va_intent_parse(const char *json, va_intent *out)
{
    if (!json || !out) return -1;
    memset(out, 0, sizeof(*out));

    if (va_json_get_string(json, "intent", out->intent,
                           sizeof(out->intent)) < 0 || !out->intent[0])
        return -1;

    va_json_get_string(json, "reply", out->reply, sizeof(out->reply));

    double conf = 0.0;
    if (va_json_get_number(json, "confidence", &conf) == 0)
        out->confidence = (float)conf;

    parse_slots(json, out);
    return 0;
}

int va_intent_whitelisted(const char *intent)
{
    static const char *const allow[] = {
        "robot.stop", "robot.mode", "robot.move", "robot.scan",
        "robot.query", "chat", NULL,
    };
    if (!intent) return 0;
    for (int i = 0; allow[i]; i++)
        if (!strcmp(intent, allow[i])) return 1;
    return 0;
}

int va_intent_is_action(const char *intent)
{
    return intent && !strncmp(intent, "robot.", 6);
}

void va_intent_new_trace(char *out, size_t cap)
{
    static unsigned counter;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    unsigned c = __sync_add_and_fetch(&counter, 1);
    snprintf(out, cap, "%08x%04x", (unsigned)ts.tv_sec, c & 0xffff);
}

static void json_escape_append(char *dst, size_t cap, const char *src)
{
    size_t o = strlen(dst);
    for (const char *p = src; *p && o + 2 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            dst[o++] = '\\';
            dst[o++] = (char)c;
        } else if (c < 0x20) {
            o += (size_t)snprintf(dst + o, cap - o, "\\u%04x", c);
        } else {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';
}

int va_intent_dispatch(const va_config *cfg, const va_intent *in,
                       int timeout_ms)
{
    if (!cfg || !in) return -1;

    if (!cfg->intent_url[0] || !strncmp(cfg->intent_url, "mock://", 7)) {
        LOGI("[mock] 意图下发: intent=%s conf=%.2f slots=%d trace=%s",
             in->intent, in->confidence, in->slot_count, in->trace_id);
        return 0;
    }
    if (!va_intent_whitelisted(in->intent)) {
        LOGE("意图不在白名单，拒绝下发: %s", in->intent);
        return -1;
    }

    char body[2048];
    snprintf(body, sizeof(body),
             "{\"intent\":\"%s\",\"confidence\":%.3f,\"trace_id\":\"%s\","
             "\"reply\":\"",
             in->intent, in->confidence, in->trace_id);
    json_escape_append(body, sizeof(body), in->reply);
    size_t o = strlen(body);
    snprintf(body + o, sizeof(body) - o, "\",\"slots\":{");

    for (int i = 0; i < in->slot_count; i++) {
        o = strlen(body);
        if (o + 1 >= sizeof(body)) break;
        snprintf(body + o, sizeof(body) - o, "%s\"%s\":\"", i ? "," : "",
                 in->slots[i][0]);
        json_escape_append(body, sizeof(body), in->slots[i][1]);
        o = strlen(body);
        snprintf(body + o, sizeof(body) - o, "\"");
    }
    o = strlen(body);
    snprintf(body + o, sizeof(body) - o, "}}");

    char headers[256];
    headers[0] = '\0';
    if (cfg->intent_token[0])
        snprintf(headers, sizeof(headers), "X-Auth-Token: %s\r\n",
                 cfg->intent_token);

    char resp[1024];
    int status = 0;
    uint64_t t0 = va_now_ms();
    if (va_http_request("POST", cfg->intent_url, headers, body, resp,
                        sizeof(resp), timeout_ms, &status) < 0) {
        LOGE("意图下发失败（网络）: %s", in->intent);
        return -1;
    }
    LOGI("意图下发 %s -> HTTP %d (%llums) resp=%.120s", in->intent, status,
         (unsigned long long)(va_now_ms() - t0), resp);
    return status == 200 ? 0 : -1;
}
