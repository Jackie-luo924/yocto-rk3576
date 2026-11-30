/*
 * test_libavtp.c - 主机端验证 eavb_agent 的 libavtp 用法（talker→listener 往返）
 * 用主机 gcc + libavtp 源码编译，模拟一个 AAF PDU 的打包与解析，
 * 验证字段编码与 Jetson 侧（同用 libavtp）线格式兼容。
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include "avtp.h"
#include "avtp_aaf.h"

int main(void)
{
    const uint64_t SID = 0xAABBCCDDEEFF0001ULL;
    const int CH = 2, DEPTH = 16;
    const size_t DATA_LEN = 6 * CH * 2; /* FRAMES_PER_PDU=6, S16_LE */

    uint8_t buf[sizeof(struct avtp_stream_pdu) + 64];
    struct avtp_stream_pdu *pdu = (struct avtp_stream_pdu *)buf;

    /* ---- Talker 端打包（与 eavb_agent run_talker 一致） ---- */
    avtp_aaf_pdu_init(pdu);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TV, 1);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_ID, SID);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_FORMAT, AVTP_AAF_FORMAT_INT_16BIT);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_NSR, AVTP_AAF_PCM_NSR_48KHZ);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_CHAN_PER_FRAME, CH);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_BIT_DEPTH, DEPTH);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_STREAM_DATA_LEN, DATA_LEN);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SP, AVTP_AAF_PCM_SP_NORMAL);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_TIMESTAMP, 0xDEADBEEF);
    avtp_aaf_pdu_set(pdu, AVTP_AAF_FIELD_SEQ_NUM, 42);
    for (size_t i = 0; i < DATA_LEN; i++)
        pdu->avtp_payload[i] = (uint8_t)(i + 1);

    /* ---- Listener 端解析（与 eavb_agent run_listener 一致） ---- */
    uint32_t subtype;
    avtp_pdu_get((struct avtp_common_pdu *)pdu, AVTP_FIELD_SUBTYPE, &subtype);
    assert(subtype == AVTP_SUBTYPE_AAF);

    uint64_t rsid, seq, dlen, ts, nsr, ch, depth, fmt;
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_STREAM_ID, &rsid);
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_SEQ_NUM, &seq);
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_STREAM_DATA_LEN, &dlen);
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_TIMESTAMP, &ts);
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_NSR, &nsr);
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_CHAN_PER_FRAME, &ch);
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_BIT_DEPTH, &depth);
    avtp_aaf_pdu_get(pdu, AVTP_AAF_FIELD_FORMAT, &fmt);

    assert(rsid == SID);
    assert(seq == 42);
    assert(dlen == DATA_LEN);
    assert(ts == 0xDEADBEEF);
    assert(nsr == AVTP_AAF_PCM_NSR_48KHZ);
    assert(ch == CH);
    assert(depth == DEPTH);
    assert(fmt == AVTP_AAF_FORMAT_INT_16BIT);
    for (size_t i = 0; i < DATA_LEN; i++)
        assert(pdu->avtp_payload[i] == (uint8_t)(i + 1));

    printf("libavtp AAF talker->listener round-trip: PASS\n");
    printf("  sizeof(avtp_stream_pdu)=%zu, DATA_LEN=%zu, total PDU=%zu\n",
           sizeof(struct avtp_stream_pdu), DATA_LEN,
           sizeof(struct avtp_stream_pdu) + DATA_LEN);
    printf("  FORMAT=0x%02llx NSR=0x%02llx CH=%llu DEPTH=%llu\n",
           (unsigned long long)fmt, (unsigned long long)nsr,
           (unsigned long long)ch, (unsigned long long)depth);

    /* 打印线格式前 24 字节，便于与 Jetson 侧抓包比对 */
    printf("  wire bytes[0..23]:");
    for (int i = 0; i < 24; i++) printf(" %02x", buf[i]);
    printf("\n");
    return 0;
}
