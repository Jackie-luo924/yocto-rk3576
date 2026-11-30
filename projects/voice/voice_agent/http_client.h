/*
 * http_client.h - 最小 HTTP/1.1 客户端（无 TLS）
 */
#ifndef VA_HTTP_CLIENT_H
#define VA_HTTP_CLIENT_H

#include <stddef.h>

typedef struct {
    char host[128];
    char port[8];
    char path[256];
} va_url;

/* 仅支持 http://host[:port]/path；成功返回 0 */
int va_url_parse(const char *url, va_url *u);

/*
 * 发送请求并读取完整响应体。
 * 返回 0 表示 HTTP 交互完成（需检查 *status），-1 表示网络/解析失败。
 */
int va_http_request(const char *method, const char *url,
                    const char *extra_headers, const char *body,
                    char *resp, size_t resp_cap, int timeout_ms, int *status);

#endif /* VA_HTTP_CLIENT_H */
