/*
 * json_min.h - 极简 JSON 取值工具（仅用于受控的 LLM/意图输出）
 */
#ifndef VA_JSON_MIN_H
#define VA_JSON_MIN_H

#include <stddef.h>

/* 取顶层/嵌套的字符串字段；成功返回 0 */
int va_json_get_string(const char *json, const char *key, char *out, size_t cap);
/* 取数值字段；成功返回 0 */
int va_json_get_number(const char *json, const char *key, double *out);
/* 解码 JSON 字符串转义（不含首尾引号），返回输出长度 */
int va_json_unescape(const char *s, size_t len, char *out, size_t cap);

#endif /* VA_JSON_MIN_H */
