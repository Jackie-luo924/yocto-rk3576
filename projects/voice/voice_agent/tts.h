/*
 * tts.h - 外部 TTS 进程 + 异步播放队列
 *
 * 契约：文本写入命令 stdin；命令把 16k/1ch/S16LE PCM 写到 stdout。
 * 本模块负责 16k->48k/2ch 重采样并写入下行 ring。
 */
#ifndef VA_TTS_H
#define VA_TTS_H

#include <stdint.h>
#include <pthread.h>

#include "common.h"
#include "config.h"
#include "pcm_ring.h"

#define VA_TTS_QMAX 2

typedef struct {
    char cmd[VA_CMD_MAX];
    int  timeout_ms;
    int  out_rate;
    int  out_ch;

    va_pcm_ring *downlink;

    pthread_t th;
    int running;
    int started;

    pthread_mutex_t lock;
    pthread_cond_t  cond;
    char queue[VA_TTS_QMAX][VA_TEXT_MAX];
    int  qh;
    int  qt;
    int  qcount;
    int  worker_active;

    uint64_t synth_count;
} va_tts;

int  va_tts_init(va_tts *t, const va_config *cfg, va_pcm_ring *downlink);
int  va_tts_start(va_tts *t);
void va_tts_stop(va_tts *t);

/* 入队并立即返回；队列满时最多等 500ms，仍失败则丢弃 */
int  va_tts_speak(va_tts *t, const char *text);
/* 是否仍在合成或播放（用于半双工门控） */
int  va_tts_busy(va_tts *t);

#endif /* VA_TTS_H */
