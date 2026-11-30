/*
 * llm_client.h - RK1828 OpenAI 兼容接口的流式客户端
 */
#ifndef VA_LLM_CLIENT_H
#define VA_LLM_CLIENT_H

#include "config.h"

typedef void (*va_llm_delta_cb)(const char *delta, void *user);

/*
 * messages_json 为 JSON 数组文本。
 * 成功返回 0；网络/HTTP 错误返回 -1。delta 回调按 token 流式触发。
 */
int va_llm_chat_stream(const va_config *cfg, const char *messages_json,
                       va_llm_delta_cb cb, void *user);

#endif /* VA_LLM_CLIENT_H */
