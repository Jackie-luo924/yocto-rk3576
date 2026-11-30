/*
 * common.c - 日志、时间、字节序与文本工具
 */
#define _GNU_SOURCE
#include "common.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int g_log_level = VA_LOG_INFO;

void va_log_set_level(int level)
{
    if (level < VA_LOG_ERROR) level = VA_LOG_ERROR;
    if (level > VA_LOG_DEBUG) level = VA_LOG_DEBUG;
    g_log_level = level;
}

int va_log_get_level(void)
{
    return g_log_level;
}

int va_log_level_from_string(const char *s)
{
    if (!s) return -1;
    if (!strcmp(s, "error")) return VA_LOG_ERROR;
    if (!strcmp(s, "warn"))  return VA_LOG_WARN;
    if (!strcmp(s, "info"))  return VA_LOG_INFO;
    if (!strcmp(s, "debug")) return VA_LOG_DEBUG;
    return -1;
}

void va_log(int level, const char *fmt, ...)
{
    if (level > g_log_level) return;

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);

    char tbuf[32];
    strftime(tbuf, sizeof(tbuf), "%m-%d %H:%M:%S", &tm);

    static const char *tag[] = { "E", "W", "I", "D" };
    fprintf(stderr, "%s.%03ld [%s] ", tbuf, ts.tv_nsec / 1000000,
            (level >= 0 && level <= 3) ? tag[level] : "?");

    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fflush(stderr);
}

uint64_t va_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

void va_sleep_ms(int ms)
{
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

void va_swap16(void *p, size_t bytes)
{
    uint8_t *b = (uint8_t *)p;
    size_t n = bytes & ~(size_t)1;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint8_t t = b[i];
        b[i] = b[i + 1];
        b[i + 1] = t;
    }
}

void va_trim(char *s)
{
    if (!s) return;
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);

    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
}
