/*
 * config.c - key=value 配置加载
 */
#define _GNU_SOURCE
#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SET_STR(field) do { \
    snprintf(cfg->field, sizeof(cfg->field), "%s", value); \
} while (0)

static int parse_bool(const char *v, int *out)
{
    if (!v) return -1;
    if (!strcmp(v, "1") || !strcasecmp(v, "true") ||
        !strcasecmp(v, "yes") || !strcasecmp(v, "on")) {
        *out = 1;
        return 0;
    }
    if (!strcmp(v, "0") || !strcasecmp(v, "false") ||
        !strcasecmp(v, "no") || !strcasecmp(v, "off")) {
        *out = 0;
        return 0;
    }
    return -1;
}

void va_config_defaults(va_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));

    cfg->enabled = 1;
    snprintf(cfg->log_level, sizeof(cfg->log_level), "info");

    snprintf(cfg->backend, sizeof(cfg->backend), "avtp");
    snprintf(cfg->ifname, sizeof(cfg->ifname), "eth0");
    cfg->dst_mac[0] = '\0';
    snprintf(cfg->uplink_stream_id, sizeof(cfg->uplink_stream_id),
             "00:00:00:00:00:00:00:02");
    snprintf(cfg->downlink_stream_id, sizeof(cfg->downlink_stream_id),
             "00:00:00:00:00:00:00:01");
    cfg->uplink_rate = 16000;
    cfg->uplink_ch = 1;
    cfg->downlink_rate = 48000;
    cfg->downlink_ch = 2;
    cfg->uplink_frames_per_pdu = 6;
    cfg->downlink_frames_per_pdu = 6;
    cfg->mtt_us = 500;
    cfg->uplink_file[0] = '\0';
    cfg->downlink_file[0] = '\0';
    cfg->file_loop = 0;
    cfg->ring_ms = 2000;

    cfg->vad_threshold = 0.02f;
    cfg->vad_silence_ms = 500;
    cfg->vad_min_speech_ms = 200;
    cfg->vad_preroll_ms = 300;

    snprintf(cfg->kws_mode, sizeof(cfg->kws_mode), "asr");
    snprintf(cfg->kws_phrase, sizeof(cfg->kws_phrase), "你好机器人");
    cfg->kws_engine_cmd[0] = '\0';
    cfg->kws_followup_ms = 8000;
    cfg->kws_threshold = 0.8f;
    cfg->kws_cooldown_ms = 2000;

    cfg->asr_cmd[0] = '\0';
    cfg->asr_timeout_ms = 5000;

    cfg->tts_cmd[0] = '\0';
    cfg->tts_timeout_ms = 8000;
    cfg->tts_speaker = 0;
    cfg->tts_speed = 1.0f;

    snprintf(cfg->llm_url, sizeof(cfg->llm_url),
             "http://127.0.0.1:8082/v1/chat/completions");
    snprintf(cfg->llm_model, sizeof(cfg->llm_model), "qwen3-4b");
    cfg->llm_api_key[0] = '\0';
    cfg->llm_max_context = 2048;
    cfg->llm_timeout_ms = 3000;

    cfg->intent_url[0] = '\0';
    cfg->intent_token[0] = '\0';
    cfg->intent_timeout_ms = 1500;
    cfg->intent_min_confidence = 0.7f;

    snprintf(cfg->state_file, sizeof(cfg->state_file),
             "/data/vendor/voice/state");
    snprintf(cfg->health_file, sizeof(cfg->health_file),
             "/data/vendor/voice/health");
}

int va_config_set(va_config *cfg, const char *key, const char *value)
{
    int b;

    if (!strcmp(key, "voice.enabled")) {
        if (parse_bool(value, &b) < 0) return -1;
        cfg->enabled = b;
    } else if (!strcmp(key, "voice.log.level")) {
        SET_STR(log_level);
    } else if (!strcmp(key, "voice.audio.backend")) {
        SET_STR(backend);
    } else if (!strcmp(key, "voice.audio.ifname") ||
               !strcmp(key, "voice.uplink.ifname")) {
        SET_STR(ifname);
    } else if (!strcmp(key, "voice.audio.dst_mac")) {
        SET_STR(dst_mac);
    } else if (!strcmp(key, "voice.uplink.stream_id")) {
        SET_STR(uplink_stream_id);
    } else if (!strcmp(key, "voice.downlink.stream_id")) {
        SET_STR(downlink_stream_id);
    } else if (!strcmp(key, "voice.uplink.rate")) {
        cfg->uplink_rate = atoi(value);
    } else if (!strcmp(key, "voice.uplink.channels")) {
        cfg->uplink_ch = atoi(value);
    } else if (!strcmp(key, "voice.downlink.rate")) {
        cfg->downlink_rate = atoi(value);
    } else if (!strcmp(key, "voice.downlink.channels")) {
        cfg->downlink_ch = atoi(value);
    } else if (!strcmp(key, "voice.audio.frames_per_pdu")) {
        cfg->uplink_frames_per_pdu = atoi(value);
        cfg->downlink_frames_per_pdu = atoi(value);
    } else if (!strcmp(key, "voice.uplink.frames_per_pdu")) {
        cfg->uplink_frames_per_pdu = atoi(value);
    } else if (!strcmp(key, "voice.downlink.frames_per_pdu")) {
        cfg->downlink_frames_per_pdu = atoi(value);
    } else if (!strcmp(key, "voice.audio.mtt_us")) {
        cfg->mtt_us = atoi(value);
    } else if (!strcmp(key, "voice.audio.uplink_file")) {
        SET_STR(uplink_file);
    } else if (!strcmp(key, "voice.audio.downlink_file")) {
        SET_STR(downlink_file);
    } else if (!strcmp(key, "voice.audio.file_loop")) {
        if (parse_bool(value, &b) < 0) return -1;
        cfg->file_loop = b;
    } else if (!strcmp(key, "voice.audio.ring_ms")) {
        cfg->ring_ms = atoi(value);
    } else if (!strcmp(key, "voice.vad.threshold")) {
        cfg->vad_threshold = (float)atof(value);
    } else if (!strcmp(key, "voice.vad.silence_ms")) {
        cfg->vad_silence_ms = atoi(value);
    } else if (!strcmp(key, "voice.vad.min_speech_ms")) {
        cfg->vad_min_speech_ms = atoi(value);
    } else if (!strcmp(key, "voice.vad.preroll_ms")) {
        cfg->vad_preroll_ms = atoi(value);
    } else if (!strcmp(key, "voice.kws.mode")) {
        SET_STR(kws_mode);
    } else if (!strcmp(key, "voice.kws.phrase")) {
        SET_STR(kws_phrase);
    } else if (!strcmp(key, "voice.kws.engine_cmd")) {
        SET_STR(kws_engine_cmd);
    } else if (!strcmp(key, "voice.kws.followup_ms")) {
        cfg->kws_followup_ms = atoi(value);
    } else if (!strcmp(key, "voice.kws.threshold")) {
        cfg->kws_threshold = (float)atof(value);
    } else if (!strcmp(key, "voice.kws.cooldown_ms")) {
        cfg->kws_cooldown_ms = atoi(value);
    } else if (!strcmp(key, "voice.asr.cmd")) {
        SET_STR(asr_cmd);
    } else if (!strcmp(key, "voice.asr.timeout_ms")) {
        cfg->asr_timeout_ms = atoi(value);
    } else if (!strcmp(key, "voice.tts.cmd")) {
        SET_STR(tts_cmd);
    } else if (!strcmp(key, "voice.tts.timeout_ms")) {
        cfg->tts_timeout_ms = atoi(value);
    } else if (!strcmp(key, "voice.tts.speaker")) {
        cfg->tts_speaker = atoi(value);
    } else if (!strcmp(key, "voice.tts.speed")) {
        cfg->tts_speed = (float)atof(value);
    } else if (!strcmp(key, "voice.llm.url")) {
        SET_STR(llm_url);
    } else if (!strcmp(key, "voice.llm.model")) {
        SET_STR(llm_model);
    } else if (!strcmp(key, "voice.llm.api_key")) {
        SET_STR(llm_api_key);
    } else if (!strcmp(key, "voice.llm.max_context")) {
        cfg->llm_max_context = atoi(value);
    } else if (!strcmp(key, "voice.llm.timeout_ms")) {
        cfg->llm_timeout_ms = atoi(value);
    } else if (!strcmp(key, "voice.intent.url")) {
        SET_STR(intent_url);
    } else if (!strcmp(key, "voice.intent.token")) {
        SET_STR(intent_token);
    } else if (!strcmp(key, "voice.intent.timeout_ms")) {
        cfg->intent_timeout_ms = atoi(value);
    } else if (!strcmp(key, "voice.intent.min_confidence")) {
        cfg->intent_min_confidence = (float)atof(value);
    } else if (!strcmp(key, "voice.state_file")) {
        SET_STR(state_file);
    } else if (!strcmp(key, "voice.health_file")) {
        SET_STR(health_file);
    } else {
        LOGW("未知配置项: %s", key);
        return 1;
    }
    return 0;
}

static void strip_comment(char *line)
{
    for (char *p = line; *p; p++) {
        if (*p == '#' && (p == line || isspace((unsigned char)p[-1]))) {
            *p = '\0';
            return;
        }
    }
}

int va_config_load(va_config *cfg, const char *path)
{
    va_config_defaults(cfg);

    FILE *f = fopen(path, "r");
    if (!f) {
        LOGW("配置文件不可读: %s (%s)，使用默认配置", path, strerror(errno));
        return -1;
    }

    char line[1024];
    int lineno = 0;
    int bad = 0;

    while (fgets(line, sizeof(line), f)) {
        lineno++;
        strip_comment(line);
        va_trim(line);
        if (!line[0]) continue;

        char *eq = strchr(line, '=');
        if (!eq) {
            LOGE("%s:%d 缺少 '=': %s", path, lineno, line);
            bad = 1;
            continue;
        }
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        va_trim(key);
        va_trim(val);

        int r = va_config_set(cfg, key, val);
        if (r < 0) {
            LOGE("%s:%d 非法取值 %s=%s", path, lineno, key, val);
            bad = 1;
        }
    }
    fclose(f);

    if (bad) return -2;

    /* 基本校验与降级 */
    if (strcmp(cfg->kws_mode, "off") &&
        strcmp(cfg->kws_mode, "asr") &&
        strcmp(cfg->kws_mode, "engine")) {
        LOGE("voice.kws.mode 非法: %s（应为 off/asr/engine）", cfg->kws_mode);
        return -2;
    }
    if (!strcmp(cfg->kws_mode, "engine") && !cfg->kws_engine_cmd[0]) {
        LOGW("voice.kws.mode=engine 但未配置 engine_cmd，自动降级为 asr");
        snprintf(cfg->kws_mode, sizeof(cfg->kws_mode), "asr");
    }
    if (cfg->uplink_rate <= 0 || cfg->downlink_rate <= 0 ||
        cfg->uplink_ch <= 0 || cfg->downlink_ch <= 0 ||
        cfg->uplink_frames_per_pdu <= 0 ||
        cfg->downlink_frames_per_pdu <= 0) {
        LOGE("音频参数非法: up=%d/%d/%d down=%d/%d/%d",
             cfg->uplink_rate, cfg->uplink_ch, cfg->uplink_frames_per_pdu,
             cfg->downlink_rate, cfg->downlink_ch, cfg->downlink_frames_per_pdu);
        return -2;
    }
    if (!strcmp(cfg->backend, "avtp") && !cfg->dst_mac[0]) {
        LOGW("avtp 模式未配置 voice.audio.dst_mac，下行无法发送");
    }
    if (!strcmp(cfg->backend, "file") &&
        (!cfg->uplink_file[0] || !cfg->downlink_file[0])) {
        LOGE("file 模式需要配置 voice.audio.uplink_file 与 downlink_file");
        return -2;
    }
    return 0;
}
