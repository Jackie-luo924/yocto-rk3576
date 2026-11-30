/*
 * kws.h - 唤醒词：一级 KWS 引擎（外部进程） + 二级 ASR 文本匹配兜底
 *
 * 外部 KWS 进程契约：
 *   stdin  : 16k/1ch/S16LE 持续 PCM
 *   stdout : 命中时输出一行 "WAKE <keyword> <score>"
 *            可选 "REMAINDER <text>" 表示同句剩余命令
 */
#ifndef VA_KWS_H
#define VA_KWS_H

#include <stdint.h>
#include <sys/types.h>

#include "common.h"
#include "config.h"

enum {
    VA_KWS_MODE_OFF = 0,
    VA_KWS_MODE_ASR,
    VA_KWS_MODE_ENGINE,
};

enum {
    VA_KWS_BACKEND_ENGINE = 1,
    VA_KWS_BACKEND_ASR = 2,
};

typedef struct {
    int    type;                    /* 1=WAKE 2=ERROR 3=END */
    char   keyword[VA_PHRASE_MAX];
    float  score;
    uint64_t ts_ms;
    int    backend;
    char   remainder[256];
} va_kws_event;

typedef struct {
    int    mode;
    char   phrase[VA_PHRASE_MAX];
    float  threshold;
    char   engine_cmd[VA_CMD_MAX];
    char   norm_phrase[VA_PHRASE_MAX];

    int    engine_ok;
    pid_t  pid;
    int    in_fd;
    int    out_fd;
    char   outbuf[4096];
    size_t outlen;
} va_kws;

int  va_kws_init(va_kws *k, const va_config *cfg);
void va_kws_free(va_kws *k);

/* 启动/停止外部 KWS 引擎；init 中已按 mode 自动启动 */
int  va_kws_engine_start(va_kws *k);
void va_kws_engine_stop(va_kws *k);
void va_kws_engine_feed(va_kws *k, const int16_t *pcm, uint32_t frames);

/* 返回：1 有事件；0 无；-1 引擎失效（需降级） */
int  va_kws_engine_poll(va_kws *k, va_kws_event *ev);

/* 文本匹配唤醒词；命中返回 1，并填充 remainder（同句命令） */
int  va_kws_match_text(va_kws *k, const char *text, va_kws_event *ev);

#endif /* VA_KWS_H */
