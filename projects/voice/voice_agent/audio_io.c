/*
 * audio_io.c - eAVB AAF 上下行 + 文件后端
 *
 * 上行：Jetson -> RK3576，stream_id ...0002，16k/16/1ch，线上 S16BE
 * 下行：RK3576 -> Jetson，stream_id ...0001，48k/16/2ch，线上 S16BE
 * 应用层一律使用 S16LE，仅在收发边界做 BE/LE 转换。
 */
#define _GNU_SOURCE
#include "audio_io.h"
#include "agent.h"

#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "avtp.h"
#include "avtp_aaf.h"

#ifndef ETH_P_TSN
#define ETH_P_TSN 0x22F0
#endif

#define NSEC_PER_SEC  1000000000ULL
#define NSEC_PER_USEC 1000ULL
#define MAX_PDU_SIZE  1500

static int parse_mac(const char *s, uint8_t mac[6])
{
    int v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x",
               &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6)
        return -1;
    for (int i = 0; i < 6; i++) mac[i] = (uint8_t)v[i];
    return 0;
}

static int parse_stream_id(const char *s, uint64_t *id)
{
    int v[8];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x:%x:%x",
               &v[0], &v[1], &v[2], &v[3],
               &v[4], &v[5], &v[6], &v[7]) == 8) {
        *id = 0;
        for (int i = 0; i < 8; i++)
            *id = (*id << 8) | (uint8_t)v[i];
        return 0;
    }
    char *end;
    unsigned long long val = strtoull(s, &end, 16);
    if (end == s) return -1;
    *id = (uint64_t)val;
    return 0;
}

static int rate_to_nsr(uint32_t rate, uint64_t *nsr)
{
    switch (rate) {
    case 8000:  *nsr = AVTP_AAF_PCM_NSR_8KHZ;    return 0;
    case 16000: *nsr = AVTP_AAF_PCM_NSR_16KHZ;   return 0;
    case 24000: *nsr = AVTP_AAF_PCM_NSR_24KHZ;   return 0;
    case 32000: *nsr = AVTP_AAF_PCM_NSR_32KHZ;   return 0;
    case 44100: *nsr = AVTP_AAF_PCM_NSR_44_1KHZ; return 0;
    case 48000: *nsr = AVTP_AAF_PCM_NSR_48KHZ;   return 0;
    case 96000: *nsr = AVTP_AAF_PCM_NSR_96KHZ;   return 0;
    default: return -1;
    }
}

static int iface_index(int sock, const char *ifname)
{
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    size_t n = strlen(ifname);
    if (n >= sizeof(ifr.ifr_name)) n = sizeof(ifr.ifr_name) - 1;
    memcpy(ifr.ifr_name, ifname, n);
    if (ioctl(sock, SIOCGIFINDEX, &ifr) < 0) return -1;
    return ifr.ifr_ifindex;
}

static uint32_t calc_avtp_time(uint32_t mtt_us)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t ptime = (uint64_t)ts.tv_sec * NSEC_PER_SEC + ts.tv_nsec +
                     (uint64_t)mtt_us * NSEC_PER_USEC;
    return (uint32_t)(ptime % (1ULL << 32));
}

/* ---------------- 上行 ---------------- */

static void *uplink_file_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    const va_config *cfg = &a->cfg;

    FILE *f = fopen(cfg->uplink_file, "rb");
    if (!f) {
        LOGE("上行文件打开失败: %s (%s)", cfg->uplink_file, strerror(errno));
        a->uplink_ready = -1;
        return NULL;
    }

    uint32_t chunk = (uint32_t)cfg->uplink_rate / 50; /* 20ms */
    if (chunk < 1) chunk = 1;
    int16_t *buf = (int16_t *)malloc((size_t)chunk * cfg->uplink_ch *
                                     sizeof(int16_t));
    if (!buf) {
        a->uplink_ready = -1;
        fclose(f);
        return NULL;
    }

    LOGI("上行文件后端: %s (%dHz/%dch)", cfg->uplink_file,
         cfg->uplink_rate, cfg->uplink_ch);
    a->uplink_ready = 1;

    while (!a->quit) {
        size_t n = fread(buf, sizeof(int16_t) * cfg->uplink_ch, chunk, f);
        if (n == 0) {
            if (cfg->file_loop) {
                rewind(f);
                continue;
            }
            LOGI("上行文件读取结束，进入静音");
            break;
        }
        va_pcm_ring_write(&a->uplink, buf, (uint32_t)n);
        __sync_fetch_and_add(&a->uplink_frames, n);
        va_sleep_ms(20);
    }

    free(buf);
    fclose(f);
    return NULL;
}

static void *uplink_avtp_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    const va_config *cfg = &a->cfg;

    uint64_t stream_id;
    if (parse_stream_id(cfg->uplink_stream_id, &stream_id) < 0) {
        LOGE("上行 stream_id 非法: %s", cfg->uplink_stream_id);
        a->uplink_ready = -1;
        return NULL;
    }

    int fd = socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_TSN));
    if (fd < 0) {
        LOGE("上行 AF_PACKET 打开失败: %s (需要 CAP_NET_RAW)", strerror(errno));
        a->uplink_ready = -1;
        return NULL;
    }
    int ifidx = iface_index(fd, cfg->ifname);
    if (ifidx < 0) {
        LOGE("上行网口不存在: %s", cfg->ifname);
        a->uplink_ready = -1;
        close(fd);
        return NULL;
    }

    struct sockaddr_ll addr;
    memset(&addr, 0, sizeof(addr));
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons(ETH_P_TSN);
    addr.sll_ifindex = ifidx;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        LOGE("上行 bind 失败: %s", strerror(errno));
        a->uplink_ready = -1;
        close(fd);
        return NULL;
    }

    LOGI("上行 Listener: if=%s stream=%016llx %dHz/%dch",
         cfg->ifname, (unsigned long long)stream_id,
         cfg->uplink_rate, cfg->uplink_ch);
    a->uplink_ready = 1;

    uint8_t buf[MAX_PDU_SIZE];
    int have_seq = 0;
    uint8_t last_seq = 0;
    uint64_t last_log = va_now_ms();

    while (!a->quit) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 50);
        if (pr <= 0) continue;

        ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n < (ssize_t)sizeof(struct avtp_stream_pdu)) continue;

        struct avtp_stream_pdu *pdu = (struct avtp_stream_pdu *)buf;
        uint32_t subtype = 0;
        avtp_pdu_get((struct avtp_common_pdu *)pdu, AVTP_FIELD_SUBTYPE, &subtype);
        if (subtype != AVTP_SUBTYPE_AAF) continue;

        uint64_t rsid = 0;
        avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_STREAM_ID, &rsid);
        if (rsid != stream_id) continue;

        uint64_t seq = 0, dlen = 0;
        avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_SEQ_NUM, &seq);
        avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_STREAM_DATA_LEN, &dlen);

        if (have_seq) {
            uint8_t gap = (uint8_t)(seq - (last_seq + 1));
            if (gap > 0 && gap < 128)
                __sync_fetch_and_add(&a->uplink_lost, gap);
        }
        last_seq = (uint8_t)seq;
        have_seq = 1;

        size_t max_data = (size_t)n - sizeof(struct avtp_stream_pdu);
        if (dlen > max_data) dlen = max_data;

        /* 线上 S16BE -> 应用层 S16LE */
        va_swap16(pdu->avtp_payload, (size_t)dlen);

        uint32_t bytes_per_frame = (uint32_t)cfg->uplink_ch * 2;
        uint32_t frames = (uint32_t)dlen / bytes_per_frame;
        if (frames > 0) {
            va_pcm_ring_write(&a->uplink, (int16_t *)pdu->avtp_payload, frames);
            __sync_fetch_and_add(&a->uplink_frames, frames);
        }

        uint64_t now = va_now_ms();
        if (now - last_log >= 10000) {
            last_log = now;
            LOGD("上行统计: %llu 帧, 丢包 %llu",
                 (unsigned long long)a->uplink_frames,
                 (unsigned long long)a->uplink_lost);
        }
    }

    close(fd);
    return NULL;
}

static void *uplink_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    if (!strcmp(a->cfg.backend, "file"))
        return uplink_file_thread(arg);
    return uplink_avtp_thread(arg);
}

/* ---------------- 下行 ---------------- */

static void *downlink_file_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    const va_config *cfg = &a->cfg;

    FILE *f = fopen(cfg->downlink_file, "wb");
    if (!f) {
        LOGE("下行文件打开失败: %s (%s)", cfg->downlink_file, strerror(errno));
        a->downlink_ready = -1;
        return NULL;
    }
    setvbuf(f, NULL, _IONBF, 0);

    uint32_t chunk = (uint32_t)cfg->downlink_rate / 100; /* 10ms */
    if (chunk < 1) chunk = 1;
    int16_t *buf = (int16_t *)malloc((size_t)chunk * cfg->downlink_ch *
                                     sizeof(int16_t));
    if (!buf) {
        a->downlink_ready = -1;
        fclose(f);
        return NULL;
    }

    LOGI("下行文件后端: %s (%dHz/%dch)", cfg->downlink_file,
         cfg->downlink_rate, cfg->downlink_ch);
    a->downlink_ready = 1;

    while (!a->quit) {
        uint32_t n = va_pcm_ring_read(&a->downlink, buf, chunk);
        if (n == 0) {
            va_sleep_ms(5);
            continue;
        }
        fwrite(buf, sizeof(int16_t) * cfg->downlink_ch, n, f);
        __sync_fetch_and_add(&a->downlink_frames, n);
        va_sleep_ms(10);
    }

    free(buf);
    fclose(f);
    return NULL;
}

static void *downlink_avtp_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    const va_config *cfg = &a->cfg;

    uint64_t stream_id;
    if (parse_stream_id(cfg->downlink_stream_id, &stream_id) < 0) {
        LOGE("下行 stream_id 非法: %s", cfg->downlink_stream_id);
        a->downlink_ready = -1;
        return NULL;
    }
    uint8_t dst_mac[6];
    if (parse_mac(cfg->dst_mac, dst_mac) < 0) {
        LOGE("下行 dst_mac 非法/未配置: %s", cfg->dst_mac);
        a->downlink_ready = -1;
        return NULL;
    }
    uint64_t nsr;
    if (rate_to_nsr((uint32_t)cfg->downlink_rate, &nsr) < 0) {
        LOGE("下行采样率不支持: %d", cfg->downlink_rate);
        a->downlink_ready = -1;
        return NULL;
    }

    int fd = socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_TSN));
    if (fd < 0) {
        LOGE("下行 AF_PACKET 打开失败: %s (需要 CAP_NET_RAW)", strerror(errno));
        a->downlink_ready = -1;
        return NULL;
    }
    int ifidx = iface_index(fd, cfg->ifname);
    if (ifidx < 0) {
        LOGE("下行网口不存在: %s", cfg->ifname);
        a->downlink_ready = -1;
        close(fd);
        return NULL;
    }

    struct sockaddr_ll dst;
    memset(&dst, 0, sizeof(dst));
    dst.sll_family = AF_PACKET;
    dst.sll_protocol = htons(ETH_P_TSN);
    dst.sll_ifindex = ifidx;
    dst.sll_halen = 6;
    memcpy(dst.sll_addr, dst_mac, 6);

    const uint32_t ch = (uint32_t)cfg->downlink_ch;
    uint32_t frames = (uint32_t)cfg->downlink_frames_per_pdu;
    uint32_t max_frames = (MAX_PDU_SIZE - sizeof(struct avtp_stream_pdu)) /
                          (ch * 2);
    if (frames > max_frames) frames = max_frames;
    if (frames < 1) frames = 1;

    const size_t data_len = (size_t)frames * ch * 2;
    const size_t pdu_size = sizeof(struct avtp_stream_pdu) + data_len;

    uint8_t pdu_buf[MAX_PDU_SIZE];
    struct avtp_stream_pdu *pdu = (struct avtp_stream_pdu *)pdu_buf;
    int16_t *pcm = (int16_t *)malloc(data_len);
    if (!pcm) {
        a->downlink_ready = -1;
        close(fd);
        return NULL;
    }

    avtp_aaf_pdu_init(pdu);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TV, 1);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_ID, stream_id);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_FORMAT, AVTP_AAF_FORMAT_INT_16BIT);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_NSR, nsr);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_CHAN_PER_FRAME, ch);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_BIT_DEPTH, 16);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_DATA_LEN, data_len);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SP, AVTP_AAF_PCM_SP_NORMAL);

    LOGI("下行 Talker: if=%s dst=%s stream=%016llx %dHz/%dch %ufr/pdu",
         cfg->ifname, cfg->dst_mac, (unsigned long long)stream_id,
         cfg->downlink_rate, ch, frames);
    a->downlink_ready = 1;

    uint64_t pdu_ns = (uint64_t)frames * NSEC_PER_SEC / (uint64_t)cfg->downlink_rate;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    uint8_t seq = 0;

    while (!a->quit) {
        uint32_t avail = va_pcm_ring_avail(&a->downlink);
        if (avail < frames) {
            va_sleep_ms(2);
            clock_gettime(CLOCK_MONOTONIC, &next);
            continue;
        }

        uint32_t n = va_pcm_ring_read(&a->downlink, pcm, frames);
        if (n < frames)
            memset(pcm + (size_t)n * ch, 0,
                   (size_t)(frames - n) * ch * sizeof(int16_t));

        memcpy(pdu->avtp_payload, pcm, data_len);
        /* 应用层 S16LE -> 线上 S16BE */
        va_swap16(pdu->avtp_payload, data_len);

        avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TIMESTAMP,
                         calc_avtp_time((uint32_t)cfg->mtt_us));
        avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SEQ_NUM, seq++);

        ssize_t sn = sendto(fd, pdu, pdu_size, 0,
                            (struct sockaddr *)&dst, sizeof(dst));
        if (sn < 0 && errno != EAGAIN && errno != EINTR) {
            LOGE("下行 sendto 失败: %s", strerror(errno));
            va_sleep_ms(10);
        } else {
            __sync_fetch_and_add(&a->downlink_frames, frames);
        }

        next.tv_nsec += (long)pdu_ns;
        while (next.tv_nsec >= (long)NSEC_PER_SEC) {
            next.tv_nsec -= (long)NSEC_PER_SEC;
            next.tv_sec++;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
    }

    free(pcm);
    close(fd);
    return NULL;
}

static void *downlink_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    if (!strcmp(a->cfg.backend, "file"))
        return downlink_file_thread(arg);
    return downlink_avtp_thread(arg);
}

/* ---------------- 生命周期 ---------------- */

int va_audio_start(va_agent *a)
{
    if (!a) return -1;

    if (pthread_create(&a->audio_up_th, NULL, uplink_thread, a) != 0) {
        LOGE("上行线程创建失败");
        return -1;
    }
    if (pthread_create(&a->audio_down_th, NULL, downlink_thread, a) != 0) {
        LOGE("下行线程创建失败");
        a->quit = 1;
        pthread_join(a->audio_up_th, NULL);
        a->quit = 0;
        return -1;
    }
    a->audio_started = 1;
    return 0;
}

void va_audio_stop(va_agent *a)
{
    if (!a || !a->audio_started) return;
    pthread_join(a->audio_up_th, NULL);
    pthread_join(a->audio_down_th, NULL);
    a->audio_started = 0;
}
