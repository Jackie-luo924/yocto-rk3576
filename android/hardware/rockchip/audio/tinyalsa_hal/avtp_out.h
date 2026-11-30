/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef EAVB_OUT_H
#define EAVB_OUT_H

#include <stddef.h>

/* audio_policy_configuration.xml 中 Eavb Out 的 address 属性值 */
#define EAVB_OUT_ADDRESS "eavb"

struct eavb_out;

/*
 * 打开 eAVB (IEEE 1722 AAF) 发送通道。
 * 创建一个 AF_PACKET/ETH_P_TSN 套接字并绑定到数据面网口（br0/eth1/eth0）。
 * 返回 NULL 表示失败（无 CAP_NET_RAW 或网口不存在）。
 */
struct eavb_out *eavb_out_open(void);

/*
 * 关闭 eAVB 发送通道。
 */
void eavb_out_close(struct eavb_out *out);

/*
 * 把一段 S16LE / 48kHz / 立体声 PCM 打包成 AVTP AAF PDU 发送出去。
 * 内部按 48kHz 实时节流，模拟 ALSA pcm_write 的阻塞行为为 AudioFlinger 提供背压。
 * 返回 0；失败仅记录日志，不向框架返回错误，避免音频流被中断。
 */
int eavb_out_write(struct eavb_out *out, const void *buffer, size_t bytes);

#endif /* EAVB_OUT_H */
