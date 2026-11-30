/*
 * vad.h - 能量 VAD 端点检测（16k 单声道）
 *
 * 用法：每 10ms 调用一次 va_vad_feed。
 * 返回 2 时 seg/seg_frames 指向完整语音段（下次 feed 前有效）。
 */
#ifndef VA_VAD_H
#define VA_VAD_H

#include <stdint.h>

typedef struct {
    int   rate;
    float threshold;        /* 归一化 RMS 门限，0~1 */
    int   silence_ms;
    int   min_speech_ms;
    int   preroll_ms;

    int   in_speech;
    int   voiced_ms;        /* 起音判定累计 */
    int   silence_run_ms;
    int   speech_ms;
    uint64_t seg_start_ms;

    int16_t *preroll;
    uint32_t pre_cap;
    uint32_t pre_frames;
    uint32_t pre_pos;

    int16_t *seg;
    uint32_t seg_cap;
    uint32_t seg_frames;
} va_vad;

int  va_vad_init(va_vad *v, int rate, float threshold, int silence_ms,
                 int min_speech_ms, int preroll_ms);
void va_vad_free(va_vad *v);
void va_vad_reset(va_vad *v);

/*
 * 返回：0 无事件；1 语音开始；2 语音段结束（*seg 有效）
 */
int va_vad_feed(va_vad *v, const int16_t *pcm, uint32_t frames,
                int16_t **seg, uint32_t *seg_frames, uint64_t *start_ms);

#endif /* VA_VAD_H */
