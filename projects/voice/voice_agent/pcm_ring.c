/*
 * pcm_ring.c - 环形缓冲实现
 */
#define _GNU_SOURCE
#include "pcm_ring.h"
#include "common.h"

#include <stdlib.h>
#include <string.h>

int va_pcm_ring_init(va_pcm_ring *r, uint32_t rate, uint8_t channels,
                     uint32_t capacity_ms)
{
    memset(r, 0, sizeof(*r));
    if (rate == 0 || channels == 0 || capacity_ms == 0) return -1;

    uint32_t frames = (uint32_t)((uint64_t)rate * capacity_ms / 1000ULL);
    if (frames < 160) frames = 160;

    r->data = (int16_t *)calloc((size_t)frames * channels, sizeof(int16_t));
    if (!r->data) return -1;

    r->capacity_frames = frames;
    r->rate = rate;
    r->channels = channels;
    pthread_mutex_init(&r->lock, NULL);
    return 0;
}

void va_pcm_ring_free(va_pcm_ring *r)
{
    if (!r) return;
    pthread_mutex_destroy(&r->lock);
    free(r->data);
    r->data = NULL;
}

uint32_t va_pcm_ring_avail(va_pcm_ring *r)
{
    pthread_mutex_lock(&r->lock);
    uint64_t avail = r->write_index - r->read_index;
    pthread_mutex_unlock(&r->lock);
    return avail > r->capacity_frames ? r->capacity_frames : (uint32_t)avail;
}

uint32_t va_pcm_ring_space(va_pcm_ring *r)
{
    uint32_t avail = va_pcm_ring_avail(r);
    return r->capacity_frames - avail;
}

static void ring_copy_in(va_pcm_ring *r, uint64_t pos, const int16_t *src,
                         uint32_t frames, uint32_t ch)
{
    uint32_t cap = r->capacity_frames;
    uint32_t start = (uint32_t)(pos % cap);
    uint32_t first = cap - start;
    if (first > frames) first = frames;

    memcpy(r->data + (size_t)start * ch, src,
           (size_t)first * ch * sizeof(int16_t));
    if (frames > first) {
        memcpy(r->data, src + (size_t)first * ch,
               (size_t)(frames - first) * ch * sizeof(int16_t));
    }
}

uint32_t va_pcm_ring_write(va_pcm_ring *r, const int16_t *pcm, uint32_t frames)
{
    if (!r || !pcm || frames == 0) return 0;

    pthread_mutex_lock(&r->lock);
    const uint32_t ch = r->channels;
    const uint32_t cap = r->capacity_frames;

    if (frames >= cap) {
        /* 只保留最新 cap 帧 */
        uint32_t skip = frames - cap;
        pcm += (size_t)skip * ch;
        frames = cap;
        r->overrun += (r->write_index - r->read_index);
        r->read_index = r->write_index;
    } else {
        uint64_t avail = r->write_index - r->read_index;
        if (avail + frames > cap) {
            uint32_t drop = (uint32_t)(avail + frames - cap);
            r->read_index += drop;
            r->overrun += drop;
        }
    }

    ring_copy_in(r, r->write_index, pcm, frames, ch);
    r->write_index += frames;
    pthread_mutex_unlock(&r->lock);
    return frames;
}

uint32_t va_pcm_ring_read(va_pcm_ring *r, int16_t *pcm, uint32_t frames)
{
    if (!r || !pcm || frames == 0) return 0;

    pthread_mutex_lock(&r->lock);
    uint64_t avail64 = r->write_index - r->read_index;
    uint32_t avail = avail64 > r->capacity_frames
                     ? r->capacity_frames : (uint32_t)avail64;
    uint32_t n = frames < avail ? frames : avail;
    if (n < frames) r->underrun += frames - n;

    if (n > 0) {
        const uint32_t ch = r->channels;
        uint32_t start = (uint32_t)(r->read_index % r->capacity_frames);
        uint32_t first = r->capacity_frames - start;
        if (first > n) first = n;

        memcpy(pcm, r->data + (size_t)start * ch,
               (size_t)first * ch * sizeof(int16_t));
        if (n > first) {
            memcpy(pcm + (size_t)first * ch, r->data,
                   (size_t)(n - first) * ch * sizeof(int16_t));
        }
        r->read_index += n;
    }
    pthread_mutex_unlock(&r->lock);
    return n;
}

uint32_t va_pcm_ring_write_wait(va_pcm_ring *r, const int16_t *pcm,
                                uint32_t frames, int timeout_ms)
{
    uint32_t written = 0;
    uint64_t deadline = va_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);

    while (written < frames) {
        uint32_t space = va_pcm_ring_space(r);
        if (space == 0) {
            if (timeout_ms > 0 && va_now_ms() >= deadline) break;
            va_sleep_ms(5);
            continue;
        }
        uint32_t chunk = frames - written;
        if (chunk > space) chunk = space;
        va_pcm_ring_write(r, pcm + (size_t)written * r->channels, chunk);
        written += chunk;
    }
    return written;
}
