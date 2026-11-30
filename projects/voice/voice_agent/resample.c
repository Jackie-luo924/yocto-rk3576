/*
 * resample.c - 3 倍上采样：16k mono -> 48k stereo
 */
#include "resample.h"

#include <stddef.h>

uint32_t va_resample_16k_to_48k_stereo(const int16_t *in, uint32_t frames,
                                       int16_t *out, uint32_t out_cap,
                                       int16_t *prev)
{
    if (!in || !out || !prev) return 0;
    if (out_cap < frames * 3) frames = out_cap / 3;

    for (uint32_t i = 0; i < frames; i++) {
        int16_t x = in[i];
        int16_t p = *prev;
        int16_t mid = (int16_t)(((int32_t)p + (int32_t)x) / 2);

        int16_t *o = out + (size_t)i * 6;
        o[0] = x; o[1] = x;   /* L */
        o[2] = mid; o[3] = mid;
        o[4] = x; o[5] = x;

        *prev = x;
    }
    return frames * 3;
}
