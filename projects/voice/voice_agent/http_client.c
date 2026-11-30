/*
 * http_client.c - 最小 HTTP/1.1 客户端
 */
#define _GNU_SOURCE
#include "http_client.h"
#include "common.h"

#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

int va_url_parse(const char *url, va_url *u)
{
    memset(u, 0, sizeof(*u));
    if (!url) return -1;

    if (!strncmp(url, "http://", 7)) {
        url += 7;
    } else if (!strncmp(url, "https://", 8)) {
        LOGE("不支持 https（无 TLS）: %s", url - 8);
        return -1;
    }

    const char *slash = strchr(url, '/');
    const char *host_end = slash ? slash : url + strlen(url);
    const char *colon = memchr(url, ':', (size_t)(host_end - url));

    size_t hlen = (size_t)((colon ? colon : host_end) - url);
    if (hlen == 0 || hlen >= sizeof(u->host)) return -1;
    memcpy(u->host, url, hlen);
    u->host[hlen] = '\0';

    if (colon) {
        size_t plen = (size_t)(host_end - colon - 1);
        if (plen == 0 || plen >= sizeof(u->port)) return -1;
        memcpy(u->port, colon + 1, plen);
        u->port[plen] = '\0';
    } else {
        snprintf(u->port, sizeof(u->port), "80");
    }

    if (slash) {
        snprintf(u->path, sizeof(u->path), "%s", slash);
    } else {
        snprintf(u->path, sizeof(u->path), "/");
    }
    return 0;
}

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

/* 解码 chunked body；返回输出长度，-1 格式错误 */
static long dechunk(const char *in, size_t len, char *out, size_t cap)
{
    size_t ip = 0, op = 0;
    while (ip < len) {
        size_t line_end = ip;
        while (line_end + 1 < len &&
               !(in[line_end] == '\r' && in[line_end + 1] == '\n'))
            line_end++;
        if (line_end + 1 >= len) break;

        char sizebuf[32];
        size_t sl = line_end - ip;
        if (sl >= sizeof(sizebuf)) sl = sizeof(sizebuf) - 1;
        memcpy(sizebuf, in + ip, sl);
        sizebuf[sl] = '\0';

        char *semi = strchr(sizebuf, ';');
        if (semi) *semi = '\0';

        char *endp = NULL;
        unsigned long chunk = strtoul(sizebuf, &endp, 16);
        if (endp == sizebuf) return -1;

        ip = line_end + 2;
        if (chunk == 0) break;

        size_t avail = len - ip;
        size_t take = chunk < avail ? chunk : avail;
        if (op + take >= cap) take = cap - 1 - op;
        memcpy(out + op, in + ip, take);
        op += take;
        ip += chunk;
        if (ip + 1 < len && in[ip] == '\r' && in[ip + 1] == '\n') ip += 2;
    }
    out[op] = '\0';
    return (long)op;
}

int va_http_request(const char *method, const char *url,
                    const char *extra_headers, const char *body,
                    char *resp, size_t resp_cap, int timeout_ms, int *status)
{
    if (status) *status = 0;
    if (!method || !url || !resp || resp_cap == 0) return -1;

    va_url u;
    if (va_url_parse(url, &u) < 0) return -1;

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(u.host, u.port, &hints, &res) != 0 || !res) {
        LOGE("HTTP 域名解析失败: %s:%s", u.host, u.port);
        return -1;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -1;
    }

    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    if (connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        LOGE("HTTP 连接失败 %s:%s: %s", u.host, u.port, strerror(errno));
        freeaddrinfo(res);
        close(fd);
        return -1;
    }
    freeaddrinfo(res);

    size_t body_len = body ? strlen(body) : 0;
    char hdr[2048];
    int hn = snprintf(hdr, sizeof(hdr),
                      "%s %s HTTP/1.1\r\n"
                      "Host: %s:%s\r\n"
                      "Connection: close\r\n"
                      "Content-Type: application/json\r\n"
                      "Content-Length: %zu\r\n"
                      "%s"
                      "\r\n",
                      method, u.path, u.host, u.port, body_len,
                      extra_headers ? extra_headers : "");
    if (hn < 0 || (size_t)hn >= sizeof(hdr)) {
        close(fd);
        return -1;
    }

    if (send_all(fd, hdr, (size_t)hn) < 0 ||
        (body_len > 0 && send_all(fd, body, body_len) < 0)) {
        LOGE("HTTP 发送失败: %s", strerror(errno));
        close(fd);
        return -1;
    }

    size_t cap = resp_cap + 16384;
    char *raw = (char *)malloc(cap);
    if (!raw) {
        close(fd);
        return -1;
    }

    size_t used = 0;
    int overflow = 0;
    for (;;) {
        if (used + 1 >= cap) {
            overflow = 1;
            break;
        }
        ssize_t n = recv(fd, raw + used, cap - 1 - used, 0);
        if (n > 0) {
            used += (size_t)n;
        } else if (n == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(fd);
    raw[used] = '\0';

    if (used == 0) {
        free(raw);
        LOGE("HTTP 响应为空: %s", url);
        return -1;
    }

    int code = 0;
    if (sscanf(raw, "HTTP/%*d.%*d %d", &code) == 1 && status) *status = code;

    char *hdr_end = strstr(raw, "\r\n\r\n");
    if (!hdr_end) {
        free(raw);
        LOGE("HTTP 响应头不完整: %s", url);
        return -1;
    }
    size_t header_len = (size_t)(hdr_end - raw) + 4;
    char *bodyp = raw + header_len;
    size_t body_size = used - header_len;

    int chunked = 0;
    for (size_t i = 0; i + 18 < header_len; i++) {
        if (!strncasecmp(raw + i, "transfer-encoding:", 18)) {
            if (strcasestr(raw + i, "chunked")) chunked = 1;
            break;
        }
    }

    resp[0] = '\0';
    if (chunked) {
        long n = dechunk(bodyp, body_size, resp, resp_cap);
        if (n < 0) {
            free(raw);
            LOGE("HTTP chunked 解码失败: %s", url);
            return -1;
        }
    } else {
        size_t copy = body_size;
        if (copy >= resp_cap) copy = resp_cap - 1;
        memcpy(resp, bodyp, copy);
        resp[copy] = '\0';
    }

    free(raw);
    if (overflow) LOGW("HTTP 响应超过缓冲，已截断: %s", url);
    return 0;
}
