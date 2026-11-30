/*
 * config.h - 配置模型与加载
 *
 * 配置为 key=value 文本，默认值见 SFAD01 §7.4；文件不存在时直接使用默认值启动。
 */
#ifndef VA_CONFIG_H
#define VA_CONFIG_H

#include "common.h"

typedef struct {
    int  enabled;
    char log_level[16];

    /* 音频 */
    char backend[8];                 /* avtp / file */
    char ifname[32];
    char dst_mac[32];                /* Jetson MAC，avtp 模式必填 */
    char uplink_stream_id[32];
    char downlink_stream_id[32];
    int  uplink_rate;
    int  uplink_ch;
    int  downlink_rate;
    int  downlink_ch;
    int  uplink_frames_per_pdu;
    int  downlink_frames_per_pdu;
    int  mtt_us;
    char uplink_file[256];           /* file 模式输入（PCM S16LE 16k/1ch） */
    char downlink_file[256];         /* file 模式输出（PCM S16LE 48k/2ch） */
    int  file_loop;
    int  ring_ms;

    /* VAD */
    float vad_threshold;
    int   vad_silence_ms;
    int   vad_min_speech_ms;
    int   vad_preroll_ms;

    /* KWS */
    char  kws_mode[16];              /* off / asr / engine */
    char  kws_phrase[VA_PHRASE_MAX];
    char  kws_engine_cmd[VA_CMD_MAX];
    int   kws_followup_ms;
    float kws_threshold;
    int   kws_cooldown_ms;

    /* ASR */
    char asr_cmd[VA_CMD_MAX];
    int  asr_timeout_ms;

    /* TTS */
    char  tts_cmd[VA_CMD_MAX];
    int   tts_timeout_ms;
    int   tts_speaker;
    float tts_speed;

    /* LLM */
    char llm_url[256];
    char llm_model[64];
    char llm_api_key[128];
    int  llm_max_context;
    int  llm_timeout_ms;

    /* 车控意图 */
    char intent_url[256];
    char intent_token[128];
    int  intent_timeout_ms;
    float intent_min_confidence;

    /* 运维 */
    char state_file[256];
    char health_file[256];
} va_config;

void va_config_defaults(va_config *cfg);

/*
 * 返回 0 成功；-1 文件无法打开（调用方可用默认值继续）；
 * -2 存在非法配置项（已记录错误），调用方应退出。
 */
int va_config_load(va_config *cfg, const char *path);

/* 设置单个键，供测试与命令行覆盖使用；返回 0/-1 */
int va_config_set(va_config *cfg, const char *key, const char *value);

#endif /* VA_CONFIG_H */
