/*
 * vad.c - 能量 VAD 实现
 *
 * 策略：归一化 RMS 门限 + 60ms 起音确认 + 静音挂起 + 前置预录。
 * 适用于首期无专用 VAD 模型的场景，后续可替换为 sherpa-onnx VAD。
 */
#define _GNU_SOURCE
#include "vad.h"
#include "common.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define VAD_ATTACK_MS   60
#define VAD_MAX_SEG_SEC 15

static int seg_reserve(va_vad *v, uint32_t frames)
{
    if (v->seg_frames + frames <= v->seg_cap) return 0;

    uint32_t cap = v->seg_cap ? v->seg_cap : (uint32_t)v->rate;
    while (cap < v->seg_frames + frames) cap *= 2;
    if (cap > (uint32_t)v->rate * VAD_MAX_SEG_SEC)
        cap = (uint32_t)v->rate * VAD_MAX_SEG_SEC;

    int16_t *p = (int16_t *)realloc(v->seg, (size_t)cap * sizeof(int16_t));
    if (!p) return -1;
    v->seg = p;
    v->seg_cap = cap;
    return 0;
}

int va_vad_init(va_vad *v, int rate, float threshold, int silence_ms,
                int min_speech_ms, int preroll_ms)
{
    memset(v, 0, sizeof(*v));
    v->rate = rate;
    v->threshold = threshold;
    v->silence_ms = silence_ms;
    v->min_speech_ms = min_speech_ms;
    v->preroll_ms = preroll_ms;

    if (preroll_ms > 0) {
        v->pre_cap = (uint32_t)rate * preroll_ms / 1000;
        v->preroll = (int16_t *)calloc(v->pre_cap, sizeof(int16_t));
        if (!v->preroll) return -1;
    }
    return 0;
}

void va_vad_free(va_vad *v)
{
    if (!v) return;
    free(v->preroll);
    free(v->seg);
    memset(v, 0, sizeof(*v));
}

void va_vad_reset(va_vad *v)
{
    v->in_speech = 0;
    v->voiced_ms = 0;
    v->silence_run_ms = 0;
    v->speech_ms = 0;
    v->seg_frames = 0;
    v->pre_frames = 0;
    v->pre_pos = 0;
}

static void preroll_push(va_vad *v, const int16_t *pcm, uint32_t frames)
{
    if (!v->pre_cap) return;
    for (uint32_t i = 0; i < frames; i++) {
        v->preroll[v->pre_pos] = pcm[i];
        v->pre_pos = (v->pre_pos + 1) % v->pre_cap;
        if (v->pre_frames < v->pre_cap) v->pre_frames++;
    }
}

static void preroll_into_seg(va_vad *v)
{
    if (!v->pre_cap || v->pre_frames == 0) return;
    if (seg_reserve(v, v->pre_frames) < 0) return;

    uint32_t start = (v->pre_pos + v->pre_cap - v->pre_frames) % v->pre_cap;
    for (uint32_t i = 0; i < v->pre_frames; i++) {
        v->seg[v->seg_frames++] = v->preroll[(start + i) % v->pre_cap];
    }
}

static float chunk_rms(const int16_t *pcm, uint32_t frames)
{
    if (frames == 0) return 0.0f;
    double sum = 0.0;
    for (uint32_t i = 0; i < frames; i++) {
        double s = (double)pcm[i] / 32768.0;
        sum += s * s;
    }
    return (float)sqrt(sum / frames);
}

int va_vad_feed(va_vad *v, const int16_t *pcm, uint32_t frames,
                int16_t **seg, uint32_t *seg_frames, uint64_t *start_ms)
{
    if (!v || !pcm || frames == 0) return 0;

    uint32_t ms = frames * 1000U / (uint32_t)v->rate;
    float rms = chunk_rms(pcm, frames);
    int voiced = rms >= v->threshold;

    preroll_push(v, pcm, frames);

    if (!v->in_speech) {
        if (voiced) {
            v->voiced_ms += (int)ms;
        } else {
            v->voiced_ms = 0;
        }
        if (v->voiced_ms < VAD_ATTACK_MS) return 0;

        /* 起音：预录 + 起点后音频 */
        v->in_speech = 1;
        v->seg_frames = 0;
        v->speech_ms = 0;
        v->silence_run_ms = 0;
        v->seg_start_ms = va_now_ms() > (uint64_t)v->preroll_ms
                          ? va_now_ms() - (uint64_t)v->preroll_ms : 0;
        /* 当前块已进入 preroll，直接整体搬入语音段，避免重复 */
        preroll_into_seg(v);
        if (!v->pre_cap && seg_reserve(v, frames) == 0) {
            memcpy(v->seg + v->seg_frames, pcm,
                   (size_t)frames * sizeof(int16_t));
            v->seg_frames += frames;
        }
        return 1;
    }

    /* 语音中 */
    if (seg_reserve(v, frames) == 0) {
        memcpy(v->seg + v->seg_frames, pcm,
               (size_t)frames * sizeof(int16_t));
        v->seg_frames += frames;
    }
    v->speech_ms += (int)ms;

    if (voiced) {
        v->silence_run_ms = 0;
    } else {
        v->silence_run_ms += (int)ms;
    }

    int hard_full = v->seg_frames >= (uint32_t)v->rate * VAD_MAX_SEG_SEC;
    if (v->silence_run_ms >= v->silence_ms || hard_full) {
        int ok = v->speech_ms >= v->min_speech_ms;
        v->in_speech = 0;
        v->voiced_ms = 0;
        v->silence_run_ms = 0;

        if (!ok) {
            v->seg_frames = 0;
            v->pre_frames = 0;
            return 0;
        }

        if (seg) *seg = v->seg;
        if (seg_frames) *seg_frames = v->seg_frames;
        if (start_ms) *start_ms = v->seg_start_ms;
        return 2;
    }
    return 0;
}
