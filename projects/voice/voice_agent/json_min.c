/*
 * json_min.c - 极简 JSON 解析
 *
 * 仅支持本项目中用到的字符串与数值字段；不构建完整语法树。
 */
#define _GNU_SOURCE
#include "json_min.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *find_key_value(const char *json, const char *key)
{
    char pat[128];
    int n = snprintf(pat, sizeof(pat), "\"%s\"", key);
    if (n < 0 || (size_t)n >= sizeof(pat)) return NULL;

    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = p + n;
        while (*q && isspace((unsigned char)*q)) q++;
        if (*q == ':') {
            q++;
            while (*q && isspace((unsigned char)*q)) q++;
            return q;
        }
        p += n;
    }
    return NULL;
}

int va_json_unescape(const char *s, size_t len, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < cap; i++) {
        if (s[i] != '\\') {
            out[o++] = s[i];
            continue;
        }
        if (i + 1 >= len) break;
        char c = s[++i];
        switch (c) {
        case 'n': out[o++] = '\n'; break;
        case 'r': out[o++] = '\r'; break;
        case 't': out[o++] = '\t'; break;
        case 'b': out[o++] = '\b'; break;
        case 'f': out[o++] = '\f'; break;
        case '"': out[o++] = '"'; break;
        case '\\': out[o++] = '\\'; break;
        case '/': out[o++] = '/'; break;
        case 'u': {
            if (i + 4 >= len) { i = len; break; }
            unsigned cp = 0;
            for (int k = 0; k < 4; k++) {
                char h = s[++i];
                cp <<= 4;
                if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
            }
            if (cp < 0x80) {
                out[o++] = (char)cp;
            } else if (cp < 0x800) {
                if (o + 1 < cap) {
                    out[o++] = (char)(0xC0 | (cp >> 6));
                    out[o++] = (char)(0x80 | (cp & 0x3F));
                }
            } else {
                if (o + 2 < cap) {
                    out[o++] = (char)(0xE0 | (cp >> 12));
                    out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    out[o++] = (char)(0x80 | (cp & 0x3F));
                }
            }
            break;
        }
        default: out[o++] = c; break;
        }
    }
    out[o] = '\0';
    return (int)o;
}

int va_json_get_string(const char *json, const char *key, char *out, size_t cap)
{
    if (!json || !key || !out || cap == 0) return -1;
    const char *p = find_key_value(json, key);
    if (!p || *p != '"') return -1;
    p++;

    size_t o = 0;
    while (*p && *p != '"') {
        if (o + 1 >= cap) break;
        if (*p == '\\' && p[1]) {
            if (o + 1 < cap) out[o++] = *p;
            p++;
            if (*p && o + 1 < cap) out[o++] = *p;
            p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    return 0;
}

int va_json_get_number(const char *json, const char *key, double *out)
{
    if (!json || !key || !out) return -1;
    const char *p = find_key_value(json, key);
    if (!p) return -1;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p) return -1;
    *out = v;
    return 0;
}
