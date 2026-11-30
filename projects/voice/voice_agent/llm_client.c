/*
 * llm_client.c - 流式 chat/completions 客户端（SSE + chunked）
 */
#define _GNU_SOURCE
#include "llm_client.h"
#include "http_client.h"
#include "json_min.h"

#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* 内置 mock：无 RK1828 时用于主机联调 */
static const char *k_mock_reply =
    "{\"intent\":\"chat\",\"slots\":{},\"reply\":\"现在是十二点整。\","
    "\"confidence\":0.95}";

static int send_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = send(fd, buf, len, 0);
        if (n > 0) {
            buf += n;
            len -= (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return -1;
        }
    }
    return 0;
}

typedef struct {
    int chunked;
    int state;              /* 0=size line 1=data 2=data CRLF */
    size_t chunk_left;
    char sizebuf[32];
    size_t size_len;

    char line[4096];
    size_t line_len;

    va_llm_delta_cb cb;
    void *user;
    int done;
    int content_seen;
    int error;
} sse_ctx;

static void handle_sse_line(sse_ctx *s, char *line)
{
    while (*line && (*line == ' ' || *line == '\t')) line++;
    if (*line == '\r') return;
    if (strncmp(line, "data:", 5)) return;

    char *payload = line + 5;
    while (*payload == ' ') payload++;
    size_t plen = strlen(payload);
    while (plen > 0 && (payload[plen - 1] == '\r' ||
                        payload[plen - 1] == '\n'))
        payload[--plen] = '\0';

    if (!strcmp(payload, "[DONE]")) {
        s->done = 1;
        return;
    }

    char delta[1024];
    if (va_json_get_string(payload, "content", delta, sizeof(delta)) == 0) {
        /* va_json_get_string 返回的是带转义的原文，这里再解码一次 */
        char plain[1024];
        va_json_unescape(delta, strlen(delta), plain, sizeof(plain));
        if (plain[0]) {
            s->content_seen = 1;
            if (s->cb) s->cb(plain, s->user);
        }
    }
}

static void sse_feed_char(sse_ctx *s, char c)
{
    if (c == '\n') {
        s->line[s->line_len] = '\0';
        handle_sse_line(s, s->line);
        s->line_len = 0;
        return;
    }
    if (s->line_len + 1 < sizeof(s->line))
        s->line[s->line_len++] = c;
    else
        s->line_len = 0;
}

static void sse_feed(sse_ctx *s, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (!s->chunked) {
            sse_feed_char(s, c);
            continue;
        }

        switch (s->state) {
        case 0: /* chunk size line */
            if (c == '\n') {
                s->sizebuf[s->size_len] = '\0';
                char *semi = strchr(s->sizebuf, ';');
                if (semi) *semi = '\0';
                char *endp = NULL;
                unsigned long v = strtoul(s->sizebuf, &endp, 16);
                s->size_len = 0;
                if (endp == s->sizebuf) { s->error = 1; return; }
                if (v == 0) { s->done = 1; return; }
                s->chunk_left = v;
                s->state = 1;
            } else if (c != '\r') {
                if (s->size_len + 1 < sizeof(s->sizebuf))
                    s->sizebuf[s->size_len++] = c;
            }
            break;
        case 1: /* chunk data */
            sse_feed_char(s, c);
            if (--s->chunk_left == 0) s->state = 2;
            break;
        case 2: /* trailing CRLF */
            if (c == '\n') s->state = 0;
            break;
        }
        if (s->done) return;
    }
}

static int mock_stream(va_llm_delta_cb cb, void *user)
{
    if (!cb) return 0;
    const char *p = k_mock_reply;
    while (*p) {
        char chunk[16];
        size_t n = 0;
        while (*p && n + 1 < sizeof(chunk)) {
            unsigned char c = (unsigned char)*p;
            /* 不切断 UTF-8 多字节字符 */
            if (c >= 0x80) {
                size_t need = (c >> 5) == 0x6 ? 2 :
                              (c >> 4) == 0xE ? 3 : 4;
                if (n + need >= sizeof(chunk)) break;
                for (size_t k = 0; k < need && *p; k++) chunk[n++] = *p++;
                continue;
            }
            chunk[n++] = *p++;
        }
        chunk[n] = '\0';
        cb(chunk, user);
        va_sleep_ms(20);
    }
    return 0;
}

int va_llm_chat_stream(const va_config *cfg, const char *messages_json,
                       va_llm_delta_cb cb, void *user)
{
    if (!cfg || !messages_json) return -1;
    if (!strncmp(cfg->llm_url, "mock://", 7)) return mock_stream(cb, user);

    va_url u;
    if (va_url_parse(cfg->llm_url, &u) < 0) return -1;

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(u.host, u.port, &hints, &res) != 0 || !res) {
        LOGE("LLM 地址解析失败: %s:%s", u.host, u.port);
        return -1;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -1;
    }

    struct timeval tv;
    tv.tv_sec = cfg->llm_timeout_ms / 1000;
    tv.tv_usec = (cfg->llm_timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    if (connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        LOGE("LLM 连接失败 %s:%s: %s", u.host, u.port, strerror(errno));
        freeaddrinfo(res);
        close(fd);
        return -1;
    }
    freeaddrinfo(res);

    /* 请求体 */
    size_t need = strlen(messages_json) + 512;
    char *body = (char *)malloc(need);
    if (!body) { close(fd); return -1; }
    snprintf(body, need,
             "{\"model\":\"%s\",\"messages\":%s,\"stream\":true,"
             "\"temperature\":0.2,\"max_tokens\":256}",
             cfg->llm_model, messages_json);

    size_t body_len = strlen(body);
    char hdr[1024];
    char auth[256] = "";
    if (cfg->llm_api_key[0])
        snprintf(auth, sizeof(auth), "Authorization: Bearer %s\r\n",
                 cfg->llm_api_key);

    int hn = snprintf(hdr, sizeof(hdr),
                      "POST %s HTTP/1.1\r\n"
                      "Host: %s:%s\r\n"
                      "Connection: close\r\n"
                      "Content-Type: application/json\r\n"
                      "Accept: text/event-stream\r\n"
                      "Content-Length: %zu\r\n"
                      "%s"
                      "\r\n",
                      u.path, u.host, u.port, body_len, auth);
    if (hn < 0 || (size_t)hn >= sizeof(hdr)) {
        free(body);
        close(fd);
        return -1;
    }

    int rc = -1;
    if (send_all(fd, hdr, (size_t)hn) < 0 ||
        send_all(fd, body, body_len) < 0) {
        LOGE("LLM 请求发送失败: %s", strerror(errno));
        free(body);
        close(fd);
        return -1;
    }
    free(body);

    /* 读取响应头 */
    char head[8192];
    size_t hlen = 0;
    int head_done = 0;
    while (hlen + 1 < sizeof(head)) {
        ssize_t n = recv(fd, head + hlen, 1, 0);
        if (n <= 0) break;
        hlen++;
        if (hlen >= 4 && !memcmp(head + hlen - 4, "\r\n\r\n", 4)) {
            head_done = 1;
            break;
        }
    }
    head[hlen] = '\0';

    if (!head_done) {
        LOGE("LLM 响应头读取失败/超时");
        close(fd);
        return -1;
    }

    int status = 0;
    sscanf(head, "HTTP/%*d.%*d %d", &status);
    if (status != 200) {
        char errbuf[512] = {0};
        ssize_t n = recv(fd, errbuf, sizeof(errbuf) - 1, 0);
        if (n > 0) errbuf[n] = '\0';
        LOGE("LLM HTTP %d: %.200s", status, errbuf);
        close(fd);
        return -1;
    }

    sse_ctx s;
    memset(&s, 0, sizeof(s));
    s.chunked = strcasestr(head, "transfer-encoding:") &&
                strcasestr(head, "chunked");
    s.cb = cb;
    s.user = user;

    char buf[4096];
    uint64_t total = 0;
    while (!s.done && !s.error && total < (1u << 20)) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            total += (uint64_t)n;
            sse_feed(&s, buf, (size_t)n);
        } else if (n == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(fd);

    if (s.error) {
        LOGE("LLM SSE/chunked 解析失败");
        return -1;
    }
    if (!s.content_seen) {
        LOGE("LLM 未返回有效内容");
        return -1;
    }
    rc = 0;
    return rc;
}
