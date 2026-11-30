/*
 * kws.c - 唤醒词实现
 */
#define _GNU_SOURCE
#include "kws.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* 需要从匹配文本中剔除的中文标点（UTF-8） */
static const char *const k_puncts[] = {
    "，", "。", "！", "？", "、", "；", "：", "“", "”", "‘", "’",
    "（", "）", "《", "》", "〈", "〉", "【", "】", "…", "—", "～", "·",
    "\xEF\xBC\x8C", "\xE3\x80\x82", "\xEF\xBC\x81", "\xEF\xBC\x9F",
    "\xE3\x80\x81", "\xEF\xBC\x9B", "\xEF\xBC\x9A",
    NULL,
};

static size_t utf8_punct_len(const unsigned char *p)
{
    for (int i = 0; k_puncts[i]; i++) {
        size_t n = strlen(k_puncts[i]);
        if (!memcmp(p, k_puncts[i], n)) return n;
    }
    return 0;
}

static size_t normalize_text(const char *in, char *out, size_t cap,
                             uint16_t *offsets)
{
    if (cap == 0) return 0;
    size_t o = 0;
    const unsigned char *base = (const unsigned char *)in;
    const unsigned char *p = base;

    while (*p && o + 1 < cap) {
        size_t plen = utf8_punct_len(p);
        if (plen > 0) {
            p += plen;
            continue;
        }
        if (*p < 0x80) {
            if (isspace(*p) || ispunct(*p)) {
                p++;
                continue;
            }
            out[o] = (char)tolower(*p);
            if (offsets) offsets[o] = (uint16_t)(p - base);
            o++;
            p++;
        } else {
            out[o] = (char)*p;
            if (offsets) offsets[o] = (uint16_t)(p - base);
            o++;
            p++;
        }
    }
    out[o] = '\0';
    return o;
}

int va_kws_init(va_kws *k, const va_config *cfg)
{
    memset(k, 0, sizeof(*k));
    k->in_fd = -1;
    k->out_fd = -1;

    if (!strcmp(cfg->kws_mode, "off")) k->mode = VA_KWS_MODE_OFF;
    else if (!strcmp(cfg->kws_mode, "engine")) k->mode = VA_KWS_MODE_ENGINE;
    else k->mode = VA_KWS_MODE_ASR;

    snprintf(k->phrase, sizeof(k->phrase), "%s", cfg->kws_phrase);
    k->threshold = cfg->kws_threshold;
    snprintf(k->engine_cmd, sizeof(k->engine_cmd), "%s", cfg->kws_engine_cmd);
    normalize_text(k->phrase, k->norm_phrase, sizeof(k->norm_phrase), NULL);

    if (k->mode == VA_KWS_MODE_ENGINE) {
        if (va_kws_engine_start(k) < 0) {
            LOGW("KWS 引擎启动失败，降级为 ASR 文本匹配唤醒");
            k->mode = VA_KWS_MODE_ASR;
        }
    }
    LOGI("唤醒配置: mode=%s phrase=\"%s\" followup=%dms",
         k->mode == VA_KWS_MODE_ENGINE ? "engine" :
         (k->mode == VA_KWS_MODE_ASR ? "asr" : "off"),
         k->phrase, cfg->kws_followup_ms);
    return 0;
}

static void set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

int va_kws_engine_start(va_kws *k)
{
    if (k->engine_ok) return 0;
    if (!k->engine_cmd[0]) return -1;

    int pin[2], pout[2];
    if (pipe(pin) < 0) return -1;
    if (pipe(pout) < 0) {
        close(pin[0]); close(pin[1]);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pin[0]); close(pin[1]);
        close(pout[0]); close(pout[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(pin[0], STDIN_FILENO);
        dup2(pout[1], STDOUT_FILENO);
        close(pin[0]); close(pin[1]);
        close(pout[0]); close(pout[1]);
        execl("/bin/sh", "sh", "-c", k->engine_cmd, (char *)NULL);
        _exit(127);
    }

    close(pin[0]);
    close(pout[1]);
    k->pid = pid;
    k->in_fd = pin[1];
    k->out_fd = pout[0];
    k->outlen = 0;
    set_nonblock(k->in_fd);
    set_nonblock(k->out_fd);
    k->engine_ok = 1;
    LOGI("KWS 引擎已启动: pid=%d cmd=%s", (int)pid, k->engine_cmd);
    return 0;
}

void va_kws_engine_stop(va_kws *k)
{
    if (k->in_fd >= 0) close(k->in_fd);
    if (k->out_fd >= 0) close(k->out_fd);
    if (k->pid > 0) {
        int reaped = 0;
        kill(k->pid, SIGTERM);
        for (int i = 0; i < 50; i++) {
            int st;
            if (waitpid(k->pid, &st, WNOHANG) == k->pid) {
                reaped = 1;
                break;
            }
            va_sleep_ms(10);
        }
        if (!reaped) {
            kill(k->pid, SIGKILL);
            waitpid(k->pid, NULL, 0);
        }
    }
    k->pid = 0;
    k->in_fd = -1;
    k->out_fd = -1;
    k->engine_ok = 0;
}

void va_kws_engine_feed(va_kws *k, const int16_t *pcm, uint32_t frames)
{
    if (!k->engine_ok || k->in_fd < 0) return;

    const uint8_t *p = (const uint8_t *)pcm;
    size_t bytes = (size_t)frames * sizeof(int16_t);
    while (bytes > 0) {
        ssize_t n = write(k->in_fd, p, bytes);
        if (n > 0) {
            p += n;
            bytes -= (size_t)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            /* 引擎消费慢：丢弃本块，避免阻塞音频线程 */
            break;
        } else {
            LOGW("KWS 引擎写入失败: %s，降级为 ASR 唤醒", strerror(errno));
            va_kws_engine_stop(k);
            break;
        }
    }
}

static int parse_engine_line(const char *line, va_kws_event *ev, va_kws *k)
{
    char kw[VA_PHRASE_MAX] = {0};
    float score = 1.0f;

    if (!strncmp(line, "WAKE", 4)) {
        if (sscanf(line + 4, "%127s %f", kw, &score) < 1) {
            snprintf(kw, sizeof(kw), "%s", k->phrase);
            score = 1.0f;
        }
        memset(ev, 0, sizeof(*ev));
        ev->type = 1;
        ev->backend = VA_KWS_BACKEND_ENGINE;
        snprintf(ev->keyword, sizeof(ev->keyword), "%s", kw);
        ev->score = score;
        ev->ts_ms = va_now_ms();
        return 1;
    }
    if (!strncmp(line, "REMAINDER", 9)) {
        memset(ev, 0, sizeof(*ev));
        ev->type = 1;
        ev->backend = VA_KWS_BACKEND_ENGINE;
        snprintf(ev->keyword, sizeof(ev->keyword), "%s", k->phrase);
        ev->score = 1.0f;
        ev->ts_ms = va_now_ms();
        const char *r = line + 9;
        while (*r == ' ' || *r == '\t') r++;
        snprintf(ev->remainder, sizeof(ev->remainder), "%.250s", r);
        return 1;
    }
    if (!strncmp(line, "ERROR", 5)) {
        memset(ev, 0, sizeof(*ev));
        ev->type = 2;
        ev->backend = VA_KWS_BACKEND_ENGINE;
        ev->ts_ms = va_now_ms();
        return 1;
    }
    return 0;
}

int va_kws_engine_poll(va_kws *k, va_kws_event *ev)
{
    if (!k->engine_ok || k->out_fd < 0) return -1;

    /* 先尝试从已有缓冲取一行 */
    for (;;) {
        char *nl = memchr(k->outbuf, '\n', k->outlen);
        if (nl) {
            size_t linelen = (size_t)(nl - k->outbuf);
            char line[512];
            size_t n = linelen < sizeof(line) - 1 ? linelen : sizeof(line) - 1;
            memcpy(line, k->outbuf, n);
            line[n] = '\0';
            if (n > 0 && line[n - 1] == '\r') line[n - 1] = '\0';

            memmove(k->outbuf, nl + 1, k->outlen - linelen - 1);
            k->outlen -= linelen + 1;

            if (parse_engine_line(line, ev, k) == 1) return 1;
            continue;
        }
        break;
    }

    if (k->outlen >= sizeof(k->outbuf) - 1) k->outlen = 0;

    ssize_t n = read(k->out_fd, k->outbuf + k->outlen,
                     sizeof(k->outbuf) - 1 - k->outlen);
    if (n > 0) {
        k->outlen += (size_t)n;
        k->outbuf[k->outlen] = '\0';
        return va_kws_engine_poll(k, ev); /* 递归一次处理新数据 */
    }
    if (n == 0) {
        LOGW("KWS 引擎已退出，降级为 ASR 唤醒");
        va_kws_engine_stop(k);
        return -1;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;

    LOGW("KWS 引擎读取失败: %s，降级为 ASR 唤醒", strerror(errno));
    va_kws_engine_stop(k);
    return -1;
}

int va_kws_match_text(va_kws *k, const char *text, va_kws_event *ev)
{
    if (!text || !text[0] || !k->norm_phrase[0]) return 0;

    char norm[2048];
    uint16_t offs[2048];
    size_t nlen = normalize_text(text, norm, sizeof(norm), offs);

    char *hit = strstr(norm, k->norm_phrase);
    if (!hit) return 0;

    size_t idx = (size_t)(hit - norm);
    size_t plen = strlen(k->norm_phrase);

    memset(ev, 0, sizeof(*ev));
    ev->type = 1;
    ev->backend = VA_KWS_BACKEND_ASR;
    snprintf(ev->keyword, sizeof(ev->keyword), "%s", k->phrase);
    ev->score = 0.95f;
    ev->ts_ms = va_now_ms();

    /* 同句剩余命令：按规范化位置映射回原文偏移 */
    if (idx + plen < nlen) {
        size_t orig = offs[idx + plen];
        const char *rem = text + orig;
        for (;;) {
            const unsigned char *p = (const unsigned char *)rem;
            size_t pl = utf8_punct_len(p);
            if (pl > 0) {
                rem += pl;
                continue;
            }
            if (*rem && (isspace((unsigned char)*rem) ||
                         ispunct((unsigned char)*rem))) {
                rem++;
                continue;
            }
            break;
        }
        snprintf(ev->remainder, sizeof(ev->remainder), "%s", rem);
        va_trim(ev->remainder);
    }
    return 1;
}

void va_kws_free(va_kws *k)
{
    if (!k) return;
    va_kws_engine_stop(k);
}
