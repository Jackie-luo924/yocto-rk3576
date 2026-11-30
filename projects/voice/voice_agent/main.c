/*
 * main.c - voice_agent 入口
 */
#define _GNU_SOURCE
#include "agent.h"
#include "audio_io.h"
#include "common.h"
#include "config.h"
#include "control.h"
#include "dialog.h"
#include "tts.h"
#include "vad.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void on_signal(int signo)
{
    (void)signo;
    g_agent.quit = 1;
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "Usage: %s [--config <path>] [--log-level error|warn|info|debug]\n"
        "默认配置: $VOICE_CONFIG 或 /data/vendor/voice/voice.conf\n",
        prog);
}

int main(int argc, char **argv)
{
    const char *config_path = getenv("VOICE_CONFIG");
    if (!config_path || !config_path[0])
        config_path = "/data/vendor/voice/voice.conf";
    int cli_level = -1;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc) {
            config_path = argv[++i];
        } else if (!strcmp(argv[i], "--log-level") && i + 1 < argc) {
            cli_level = va_log_level_from_string(argv[++i]);
            if (cli_level < 0) {
                fprintf(stderr, "非法日志级别: %s\n", argv[i]);
                return 2;
            }
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(argv[0]);
            return 0;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    memset(&g_agent, 0, sizeof(g_agent));
    pthread_mutex_init(&g_agent.lock, NULL);

    int cr = va_config_load(&g_agent.cfg, config_path);
    if (cr == -2) return 2;

    int level = cli_level >= 0 ? cli_level :
                va_log_level_from_string(g_agent.cfg.log_level);
    if (level < 0) level = VA_LOG_INFO;
    va_log_set_level(level);

    if (!g_agent.cfg.enabled) {
        LOGI("voice.enabled=false，退出");
        pthread_mutex_destroy(&g_agent.lock);
        return 0;
    }

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    va_config *cfg = &g_agent.cfg;
    g_agent.started_ms = va_now_ms();

    LOGI("voice_agent 启动: config=%s backend=%s %d/%dHz",
         config_path, cfg->backend, cfg->uplink_rate, cfg->downlink_rate);

    if (va_pcm_ring_init(&g_agent.uplink, (uint32_t)cfg->uplink_rate,
                         (uint8_t)cfg->uplink_ch, (uint32_t)cfg->ring_ms) < 0 ||
        va_pcm_ring_init(&g_agent.downlink, (uint32_t)cfg->downlink_rate,
                         (uint8_t)cfg->downlink_ch, (uint32_t)cfg->ring_ms) < 0) {
        LOGE("PCM 环形缓冲初始化失败");
        return 1;
    }

    if (va_vad_init(&g_agent.vad, cfg->uplink_rate, cfg->vad_threshold,
                    cfg->vad_silence_ms, cfg->vad_min_speech_ms,
                    cfg->vad_preroll_ms) < 0) {
        LOGE("VAD 初始化失败");
        return 1;
    }

    va_kws_init(&g_agent.kws, cfg);
    va_asr_init(&g_agent.asr, cfg->asr_cmd, cfg->asr_timeout_ms);
    va_tts_init(&g_agent.tts, cfg, &g_agent.downlink);

    if (va_tts_start(&g_agent.tts) < 0)
        LOGW("TTS 未启动（未配置或线程失败）");

    if (va_audio_start(&g_agent) < 0) {
        LOGE("音频 I/O 启动失败");
        va_tts_stop(&g_agent.tts);
        return 1;
    }

    /* 等待上行就绪：AF_PACKET 权限/网口错误时快速失败，交由 init 重启 */
    for (int i = 0; i < 60 && g_agent.uplink_ready == 0; i++) va_sleep_ms(50);
    if (g_agent.uplink_ready < 0) {
        LOGE("上行音频初始化失败，退出");
        g_agent.quit = 1;
        va_audio_stop(&g_agent);
        va_tts_stop(&g_agent.tts);
        return 1;
    }
    for (int i = 0; i < 20 && g_agent.downlink_ready == 0; i++) va_sleep_ms(50);
    if (g_agent.downlink_ready < 0)
        LOGW("下行音频不可用，语音仍可识别但无法播报");

    if (va_dialog_start(&g_agent) < 0) {
        LOGE("pipeline 启动失败");
        g_agent.quit = 1;
        va_audio_stop(&g_agent);
        va_tts_stop(&g_agent.tts);
        return 1;
    }
    va_control_start(&g_agent);

    va_set_state(&g_agent, VA_STATE_IDLE);

    while (!g_agent.quit) va_sleep_ms(200);

    LOGI("voice_agent 退出中...");
    g_agent.quit = 1;
    va_dialog_stop(&g_agent);
    va_tts_stop(&g_agent.tts);
    va_control_stop(&g_agent);
    va_audio_stop(&g_agent);

    va_kws_free(&g_agent.kws);
    va_asr_free(&g_agent.asr);
    va_vad_free(&g_agent.vad);
    va_pcm_ring_free(&g_agent.uplink);
    va_pcm_ring_free(&g_agent.downlink);
    pthread_mutex_destroy(&g_agent.lock);

    LOGI("voice_agent 已退出");
    return 0;
}
