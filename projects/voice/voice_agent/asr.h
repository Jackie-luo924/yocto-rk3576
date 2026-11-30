/*
 * asr.h - 外部 ASR 进程封装
 *
 * 契约：把一段 16k/1ch/S16LE 语音写成 WAV 送入命令的 stdin；
 *       命令把识别文本（UTF-8，一行或多行取第一行）写到 stdout。
 */
#ifndef VA_ASR_H
#define VA_ASR_H

#include <stdint.h>
#include "common.h"

typedef struct {
    char cmd[VA_CMD_MAX];
    int  timeout_ms;
} va_asr;

int va_asr_init(va_asr *a, const char *cmd, int timeout_ms);
void va_asr_free(va_asr *a);

/* 返回 0 成功（out 可能为空串），-1 失败/超时 */
int va_asr_transcribe(va_asr *a, const int16_t *pcm, uint32_t frames,
                      uint32_t rate, char *out, size_t out_cap);

#endif /* VA_ASR_H */
