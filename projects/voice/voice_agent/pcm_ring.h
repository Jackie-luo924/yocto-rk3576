/*
 * pcm_ring.h - 定长 PCM 环形缓冲（交织 int16）
 *
 * 写满时覆盖最旧数据并计数 overrun；读空时返回 0 并计数 underrun。
 */
#ifndef VA_PCM_RING_H
#define VA_PCM_RING_H

#include <stdint.h>
#include <pthread.h>

typedef struct {
    int16_t *data;
    uint32_t capacity_frames;   /* 每声道帧数 */
    uint64_t read_index;        /* 单调递增帧计数 */
    uint64_t write_index;
    uint32_t rate;
    uint8_t  channels;
    uint64_t overrun;
    uint64_t underrun;
    pthread_mutex_t lock;
} va_pcm_ring;

int  va_pcm_ring_init(va_pcm_ring *r, uint32_t rate, uint8_t channels,
                      uint32_t capacity_ms);
void va_pcm_ring_free(va_pcm_ring *r);

/* 非阻塞写：空间不足时覆盖最旧数据 */
uint32_t va_pcm_ring_write(va_pcm_ring *r, const int16_t *pcm, uint32_t frames);
/* 非阻塞读：返回实际读到的帧数 */
uint32_t va_pcm_ring_read(va_pcm_ring *r, int16_t *pcm, uint32_t frames);
/* 阻塞写：等待空间，超时返回已写入帧数 */
uint32_t va_pcm_ring_write_wait(va_pcm_ring *r, const int16_t *pcm,
                                uint32_t frames, int timeout_ms);

uint32_t va_pcm_ring_avail(va_pcm_ring *r);
uint32_t va_pcm_ring_space(va_pcm_ring *r);

#endif /* VA_PCM_RING_H */
