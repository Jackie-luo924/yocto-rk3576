/*
 * common.h - voice_agent 公共定义：日志、时间、字节序、文本工具
 */
#ifndef VA_COMMON_H
#define VA_COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define VA_TEXT_MAX     512
#define VA_PHRASE_MAX   128
#define VA_CMD_MAX      512

enum {
    VA_LOG_ERROR = 0,
    VA_LOG_WARN  = 1,
    VA_LOG_INFO  = 2,
    VA_LOG_DEBUG = 3,
};

void va_log_set_level(int level);
int  va_log_get_level(void);
void va_log(int level, const char *fmt, ...);

#define LOGE(...) va_log(VA_LOG_ERROR, __VA_ARGS__)
#define LOGW(...) va_log(VA_LOG_WARN,  __VA_ARGS__)
#define LOGI(...) va_log(VA_LOG_INFO,  __VA_ARGS__)
#define LOGD(...) va_log(VA_LOG_DEBUG, __VA_ARGS__)

/* 单调时钟毫秒 */
uint64_t va_now_ms(void);
void va_sleep_ms(int ms);

/* 16bit 就地字节序交换（LE <-> BE） */
void va_swap16(void *p, size_t bytes);

/* 去掉首尾空白（就地） */
void va_trim(char *s);

/* 解析日志级别字符串，非法返回 -1 */
int va_log_level_from_string(const char *s);

#endif /* VA_COMMON_H */
