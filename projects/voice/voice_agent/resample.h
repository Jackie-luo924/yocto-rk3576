/*
 * resample.h - 16k 单声道 -> 48k 双声道（3x 线性插值）
 */
#ifndef VA_RESAMPLE_H
#define VA_RESAMPLE_H

#include <stdint.h>

/*
 * 返回产出帧数（每声道）。out_cap 为每声道容量，需 >= frames*3。
 * prev 为跨块保留的上一个输入样本，用于插值。
 */
uint32_t va_resample_16k_to_48k_stereo(const int16_t *in, uint32_t frames,
                                       int16_t *out, uint32_t out_cap,
                                       int16_t *prev);

#endif /* VA_RESAMPLE_H */
