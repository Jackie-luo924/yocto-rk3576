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

#define LOG_TAG "eavb_out"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <log/log.h>

#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>

#include "avtp.h"
#include "avtp_aaf.h"
#include "avtp_out.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

#define EAVB_RATE               48000
#define EAVB_CHANNELS           2
#define EAVB_SAMPLE_SIZE        2
#define EAVB_FRAME_SIZE         (EAVB_CHANNELS * EAVB_SAMPLE_SIZE)
/* 单包最大 240 帧（5ms）PCM 数据，24+960 字节 < 1500 MTU */
#define EAVB_MAX_PAYLOAD        (240 * EAVB_FRAME_SIZE)
/* 呈现时间提前量，与 eavb_agent 默认 --mtt 500us 相比取 10ms 更稳 */
#define EAVB_MTT_NS             10000000ULL
#define EAVB_NSEC_PER_SEC       1000000000ULL
#define EAVB_STALL_RESET_NS     200000000ULL

static const uint8_t eavb_dst_mac[ETH_ALEN] = { 0x91, 0xE0, 0xF0, 0x00, 0x00, 0x00 };
static const uint64_t eavb_stream_id = 0x0000000000000001ULL;
static const char *const eavb_iface_pref[] = { "br0", "eth1", "eth0" };

struct eavb_out {
    int fd;
    struct sockaddr_ll addr;
    uint8_t seq;
    uint64_t sent_frames;
    uint64_t start_ns;
    uint64_t send_errors;
    uint8_t pkt[sizeof(struct avtp_stream_pdu) + EAVB_MAX_PAYLOAD];
};

static uint64_t eavb_now_ns(clockid_t clk)
{
    struct timespec ts;

    clock_gettime(clk, &ts);
    return (uint64_t)ts.tv_sec * EAVB_NSEC_PER_SEC + ts.tv_nsec;
}

/* AVTP 呈现时间戳取 32 位低比特，与 eavb_agent talker 保持一致 */
static uint32_t eavb_avtp_time(void)
{
    uint64_t ptime = eavb_now_ns(CLOCK_REALTIME) + EAVB_MTT_NS;

    return (uint32_t)(ptime % (1ULL << 32));
}

static int eavb_pick_ifindex(int fd)
{
    int fallback = -1;

    for (size_t i = 0; i < ARRAY_SIZE(eavb_iface_pref); i++) {
        struct ifreq ifr;
        int idx;

        memset(&ifr, 0, sizeof(ifr));
        strncpy(ifr.ifr_name, eavb_iface_pref[i], IFNAMSIZ - 1);
        if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0)
            continue;
        idx = ifr.ifr_ifindex;
        if (fallback < 0)
            fallback = idx;

        memset(&ifr, 0, sizeof(ifr));
        strncpy(ifr.ifr_name, eavb_iface_pref[i], IFNAMSIZ - 1);
        if (ioctl(fd, SIOCGIFFLAGS, &ifr) < 0)
            continue;
        if ((ifr.ifr_flags & (IFF_UP | IFF_RUNNING)) == (IFF_UP | IFF_RUNNING)) {
            ALOGI("%s: using %s (ifindex %d)", __func__, eavb_iface_pref[i], idx);
            return idx;
        }
    }

    if (fallback >= 0)
        ALOGW("%s: no interface with carrier, fallback to ifindex %d", __func__, fallback);
    return fallback;
}

struct eavb_out *eavb_out_open(void)
{
    struct eavb_out *out;
    struct avtp_stream_pdu *pdu;
    int ifindex;
    int sndbuf = 1 << 20;

    out = (struct eavb_out *)calloc(1, sizeof(*out));
    if (!out)
        return NULL;

    out->fd = socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_TSN));
    if (out->fd < 0) {
        ALOGE("%s: create AF_PACKET socket failed: %s", __func__, strerror(errno));
        free(out);
        return NULL;
    }

    ifindex = eavb_pick_ifindex(out->fd);
    if (ifindex < 0) {
        ALOGE("%s: no usable network interface (br0/eth1/eth0)", __func__);
        close(out->fd);
        free(out);
        return NULL;
    }

    memset(&out->addr, 0, sizeof(out->addr));
    out->addr.sll_family = AF_PACKET;
    out->addr.sll_protocol = htons(ETH_P_TSN);
    out->addr.sll_ifindex = ifindex;
    out->addr.sll_halen = ETH_ALEN;
    memcpy(out->addr.sll_addr, eavb_dst_mac, ETH_ALEN);

    (void)setsockopt(out->fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    /* 固定字段只需初始化一次，写数据时只更新序号/时间戳/长度 */
    pdu = (struct avtp_stream_pdu *)out->pkt;
    avtp_aaf_pdu_init(pdu);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TV, 1);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_ID, eavb_stream_id);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_FORMAT, AVTP_AAF_FORMAT_INT_16BIT);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_NSR, AVTP_AAF_PCM_NSR_48KHZ);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_CHAN_PER_FRAME, EAVB_CHANNELS);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_BIT_DEPTH, 16);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SP, AVTP_AAF_PCM_SP_NORMAL);

    out->start_ns = eavb_now_ns(CLOCK_MONOTONIC);

    ALOGI("%s: eAVB AAF talker started, stream-id 0x%016llx",
          __func__, (unsigned long long)eavb_stream_id);
    return out;
}

void eavb_out_close(struct eavb_out *out)
{
    if (!out)
        return;

    ALOGI("%s: stopping eAVB talker, sent %llu frames, %llu send errors",
          __func__, (unsigned long long)out->sent_frames,
          (unsigned long long)out->send_errors);

    close(out->fd);
    free(out);
}

/* 按 48kHz 实时节流，为 AudioFlinger 提供与 pcm_write 类似的背压 */
static void eavb_pace(struct eavb_out *out)
{
    uint64_t now = eavb_now_ns(CLOCK_MONOTONIC);
    uint64_t target = out->start_ns +
                      out->sent_frames * EAVB_NSEC_PER_SEC / EAVB_RATE;

    if (target <= now) {
        /* 上层停顿导致严重落后时重置基准，避免后续突发补包 */
        if (now - target > EAVB_STALL_RESET_NS)
            out->start_ns = now - out->sent_frames * EAVB_NSEC_PER_SEC / EAVB_RATE;
        return;
    }

    target -= now;
    struct timespec ts = {
        .tv_sec = (time_t)(target / EAVB_NSEC_PER_SEC),
        .tv_nsec = (long)(target % EAVB_NSEC_PER_SEC),
    };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR)
        ;
}

int eavb_out_write(struct eavb_out *out, const void *buffer, size_t bytes)
{
    struct avtp_stream_pdu *pdu;
    const uint8_t *src = (const uint8_t *)buffer;
    size_t off = 0;

    if (!out || !buffer)
        return -EINVAL;

    /* 只发送完整的立体声 16bit 帧 */
    bytes &= ~(size_t)(EAVB_FRAME_SIZE - 1);
    if (bytes == 0)
        return 0;

    pdu = (struct avtp_stream_pdu *)out->pkt;

    while (off < bytes) {
        size_t len = bytes - off;
        ssize_t n;

        if (len > EAVB_MAX_PAYLOAD)
            len = EAVB_MAX_PAYLOAD;

        memcpy(pdu->avtp_payload, src + off, len);
        avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_DATA_LEN, len);
        avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TIMESTAMP, eavb_avtp_time());
        avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SEQ_NUM, out->seq++);

        n = sendto(out->fd, pdu, sizeof(*pdu) + len, 0,
                   (struct sockaddr *)&out->addr, sizeof(out->addr));
        if (n < 0) {
            if (out->send_errors == 0 || (out->send_errors % 1000) == 0)
                ALOGW("%s: sendto failed: %s", __func__, strerror(errno));
            out->send_errors++;
        }

        off += len;
    }

    out->sent_frames += bytes / EAVB_FRAME_SIZE;
    eavb_pace(out);

    return 0;
}
