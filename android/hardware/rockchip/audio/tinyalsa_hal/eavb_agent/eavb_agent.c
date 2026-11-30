/*
 * eavb_agent.c - RK3576 侧 eAVB native 服务（基于 libavtp）
 *
 * 下行 Talker:  从文件/stdin 读取 PCM(S16_LE)，用 libavtp 封装 AAF PDU，经 AF_PACKET 发出
 * 上行 Listener: 收 AAF PDU，用 libavtp 解出 PCM，写文件/stdout
 *
 * 用法:
 *   eavb_agent --talker   --if eth0 --stream-id <hex64> --rate <r> --ch <c>
 *              --dst-mac <mac> [--mtt <ms>] [input.pcm|-]
 *   eavb_agent --listener --if eth0 --stream-id <hex64> --rate <r> --ch <c>
 *              [--out out.pcm] [--verbose]
 *
 * 需 root / CAP_NET_RAW 打开 AF_PACKET。
 * 与 Jetson 侧 libavtp aaf ALSA 插件线格式兼容。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <net/ethernet.h>
#include <arpa/inet.h>
#include <linux/if_packet.h>
#include <linux/if_ether.h>

#include "avtp.h"
#include "avtp_aaf.h"

#define NSEC_PER_SEC    1000000000ULL
#define NSEC_PER_MSEC   1000000ULL
#define NSEC_PER_USEC   1000ULL
#define SAMPLE_SIZE     2   /* S16_LE */
#define FRAMES_PER_PDU  6   /* 对齐设计文档：Class A 节奏 */
#define MAX_PDU_SIZE    1500

#ifndef ETH_P_TSN
#define ETH_P_TSN       0x22F0
#endif

static int g_verbose = 0;

static void log_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[eavb] ERROR: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

static void log_info(const char *fmt, ...)
{
    if (!g_verbose) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[eavb] ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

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
    case 32000: *nsr = AVTP_AAF_PCM_NSR_32KHZ;   return 0;
    case 44100: *nsr = AVTP_AAF_PCM_NSR_44_1KHZ; return 0;
    case 48000: *nsr = AVTP_AAF_PCM_NSR_48KHZ;   return 0;
    case 88200: *nsr = AVTP_AAF_PCM_NSR_88_2KHZ; return 0;
    case 96000: *nsr = AVTP_AAF_PCM_NSR_96KHZ;   return 0;
    case 24000: *nsr = AVTP_AAF_PCM_NSR_24KHZ;   return 0;
    default: return -1;
    }
}

static int iface_index(int sock, const char *ifname)
{
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    if (ioctl(sock, SIOCGIFINDEX, &ifr) < 0) return -1;
    return ifr.ifr_ifindex;
}

/* 计算 AVTP 呈现时间戳：CLOCK_REALTIME 纳秒 + MTT，取低 32 位（与官方示例一致）
 * mtt_us 单位微秒，与 Jetson 侧 ALSA aaf 插件 mtt（纳秒）对齐：mtt_ns = mtt_us * 1000 */
static uint32_t calc_avtp_time(uint32_t mtt_us)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t ptime = (uint64_t)ts.tv_sec * NSEC_PER_SEC + ts.tv_nsec +
                     (uint64_t)mtt_us * NSEC_PER_USEC;
    return (uint32_t)(ptime % (1ULL << 32));
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "Usage:\n"
        "  %s --talker   --if <eth> --stream-id <hex64> --rate <r> --ch <c>\n"
        "                 --dst-mac <mac> [--mtt <us>] [input.pcm|-]\n"
        "  %s --listener --if <eth> --stream-id <hex64> --rate <r> --ch <c>\n"
        "                 [--out out.pcm] [--verbose]\n",
        prog, prog);
}

static int run_talker(const char *ifname, uint64_t stream_id, uint32_t rate,
                      int channels, const char *dst_mac_str, const char *in_path,
                      uint32_t mtt_us)
{
    uint8_t dst_mac[6];
    if (parse_mac(dst_mac_str, dst_mac) < 0) {
        log_err("dst-mac 格式错误: %s", dst_mac_str);
        return 2;
    }
    uint64_t nsr;
    if (rate_to_nsr(rate, &nsr) < 0) {
        log_err("不支持的采样率: %u", rate);
        return 2;
    }

    int fd = socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_TSN));
    if (fd < 0) {
        log_err("无法打开 AF_PACKET 套接字: %s (需要 root/CAP_NET_RAW)", strerror(errno));
        return 1;
    }

    int ifidx = iface_index(fd, ifname);
    if (ifidx < 0) {
        log_err("接口不存在: %s", ifname);
        close(fd);
        return 1;
    }

    struct sockaddr_ll sk_addr;
    memset(&sk_addr, 0, sizeof(sk_addr));
    sk_addr.sll_family = AF_PACKET;
    sk_addr.sll_protocol = htons(ETH_P_TSN);
    sk_addr.sll_halen = ETH_ALEN;
    sk_addr.sll_ifindex = ifidx;
    memcpy(sk_addr.sll_addr, dst_mac, ETH_ALEN);

    FILE *fin = stdin;
    if (in_path && strcmp(in_path, "-")) {
        fin = fopen(in_path, "rb");
        if (!fin) { log_err("无法打开输入 %s: %s", in_path, strerror(errno)); close(fd); return 1; }
    }

    const size_t data_len = (size_t)FRAMES_PER_PDU * channels * SAMPLE_SIZE;
    const size_t pdu_size = sizeof(struct avtp_stream_pdu) + data_len;
    uint8_t pdu_buf[MAX_PDU_SIZE];
    struct avtp_stream_pdu *pdu = (struct avtp_stream_pdu *)pdu_buf;
    uint8_t seq_num = 0;

    /* 初始化 PDU 固定字段 */
    avtp_aaf_pdu_init(pdu);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TV, 1);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_ID, stream_id);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_FORMAT, AVTP_AAF_FORMAT_INT_16BIT);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_NSR, nsr);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_CHAN_PER_FRAME, channels);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_BIT_DEPTH, 16);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_DATA_LEN, data_len);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SP, AVTP_AAF_PCM_SP_NORMAL);

    log_info("Talker: rate=%u ch=%d data_len=%zu pdu_size=%zu mtt=%uus",
             rate, channels, data_len, pdu_size, mtt_us);

    const struct timespec ts_iv = {
        .tv_sec = 0,
        .tv_nsec = (long)((uint64_t)FRAMES_PER_PDU * NSEC_PER_SEC / rate)
    };

    size_t total = 0;
    while (1) {
        memset(pdu->avtp_payload, 0, data_len);
        ssize_t n = fread(pdu->avtp_payload, 1, data_len, fin);
        if (n == 0) break;

        avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TIMESTAMP, calc_avtp_time(mtt_us));
        avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SEQ_NUM, seq_num++);

        n = sendto(fd, pdu, pdu_size, 0,
                   (struct sockaddr *)&sk_addr, sizeof(sk_addr));
        if (n < 0) {
            log_err("sendto 失败: %s", strerror(errno));
            break;
        }
        total++;
        nanosleep(&ts_iv, NULL);
    }

    log_info("Talker 发送 %zu 个 PDU", total);
    if (fin != stdin) fclose(fin);
    close(fd);
    return 0;
}

static int run_listener(const char *ifname, uint64_t stream_id, uint32_t rate,
                        int channels, const char *out_path)
{
    (void)rate; (void)channels; /* 接收端以 PDU 自带字段为准 */
    /* 用 ETH_P_ALL 注册：RK3576 内核只把 PACKET_OUTGOING（本机发出的副本）投递给
     * ETH_P_ALL 套接字；绑 0x22F0 时同机自环收不到。线格式过滤在下方按
     * subtype/stream_id 完成，故不影响与 Jetson 的正常收流。 */
    int fd = socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
    if (fd < 0) {
        log_err("无法打开 AF_PACKET 套接字: %s (需要 root/CAP_NET_RAW)", strerror(errno));
        return 1;
    }
    int ifidx = iface_index(fd, ifname);
    if (ifidx < 0) {
        log_err("接口不存在: %s", ifname);
        close(fd);
        return 1;
    }

    struct sockaddr_ll sk_addr;
    memset(&sk_addr, 0, sizeof(sk_addr));
    sk_addr.sll_family = AF_PACKET;
    sk_addr.sll_protocol = htons(ETH_P_ALL);
    sk_addr.sll_ifindex = ifidx;
    if (bind(fd, (struct sockaddr *)&sk_addr, sizeof(sk_addr)) < 0) {
        log_err("bind 失败: %s", strerror(errno));
        close(fd);
        return 1;
    }

    FILE *fout = stdout;
    if (out_path) {
        fout = fopen(out_path, "wb");
        if (!fout) { log_err("无法打开输出 %s: %s", out_path, strerror(errno)); close(fd); return 1; }
    }

    log_info("Listener: 期望 stream_id=%016llx if=%s",
             (unsigned long long)stream_id, ifname);

    uint8_t buf[MAX_PDU_SIZE];
    uint64_t total = 0, lost = 0;
    int have_seq = 0;
    uint8_t last_seq = 0;

    while (1) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            log_err("recv 失败: %s", strerror(errno));
            break;
        }
        if (n < (ssize_t)sizeof(struct avtp_stream_pdu))
            continue;

        struct avtp_stream_pdu *pdu = (struct avtp_stream_pdu *)buf;

        uint32_t subtype;
        avtp_pdu_get((struct avtp_common_pdu *)pdu, AVTP_FIELD_SUBTYPE, &subtype);
        if (subtype != AVTP_SUBTYPE_AAF)
            continue;

        uint64_t rsid;
        avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_STREAM_ID, &rsid);
        if (rsid != stream_id)
            continue;

        uint64_t seq, dlen;
        avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_SEQ_NUM, &seq);
        avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_STREAM_DATA_LEN, &dlen);

        /* 丢包检测 */
        if (have_seq) {
            uint8_t gap = (uint8_t)(seq - (last_seq + 1));
            if (gap > 0 && gap < 128) lost += gap;
        }
        last_seq = (uint8_t)seq;
        have_seq = 1;

        fwrite(pdu->avtp_payload, 1, dlen, fout);
        total++;
        if (g_verbose && (total % 1000 == 0))
            log_info("已收 %llu PDU, 丢包 %llu",
                     (unsigned long long)total, (unsigned long long)lost);
    }

    log_info("Listener 结束: 收 %llu PDU, 丢包 %llu",
             (unsigned long long)total, (unsigned long long)lost);
    if (fout != stdout) fclose(fout);
    close(fd);
    return 0;
}

int main(int argc, char **argv)
{
    int talker = 0, listener = 0;
    const char *ifname = NULL;
    const char *dst_mac_str = NULL;
    const char *stream_id_str = NULL;
    const char *out_path = NULL;
    const char *in_path = NULL;
    uint32_t rate = 0;
    int channels = 0;
    uint32_t mtt_us = 500;  /* 默认 500µs MTT，与 Jetson aaf 插件 mtt=500000ns 对齐 */

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--talker"))        talker = 1;
        else if (!strcmp(argv[i], "--listener")) listener = 1;
        else if (!strcmp(argv[i], "--if") && i+1 < argc)        ifname = argv[++i];
        else if (!strcmp(argv[i], "--dst-mac") && i+1 < argc)   dst_mac_str = argv[++i];
        else if (!strcmp(argv[i], "--stream-id") && i+1 < argc) stream_id_str = argv[++i];
        else if (!strcmp(argv[i], "--rate") && i+1 < argc)      rate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ch") && i+1 < argc)        channels = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i+1 < argc)       out_path = argv[++i];
        else if (!strcmp(argv[i], "--mtt") && i+1 < argc)       mtt_us = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--verbose"))                 g_verbose = 1;
        else if (argv[i][0] != '-')                             in_path = argv[i];
        else { usage(argv[0]); return 2; }
    }

    if ((talker == listener) || !ifname || !stream_id_str || !rate || !channels) {
        usage(argv[0]);
        return 2;
    }

    uint64_t stream_id;
    if (parse_stream_id(stream_id_str, &stream_id) < 0) {
        log_err("stream-id 格式错误: %s", stream_id_str);
        return 2;
    }

    if (talker) {
        if (!dst_mac_str) { log_err("talker 需要 --dst-mac"); return 2; }
        return run_talker(ifname, stream_id, rate, channels, dst_mac_str, in_path, mtt_us);
    } else {
        return run_listener(ifname, stream_id, rate, channels, out_path);
    }
}
