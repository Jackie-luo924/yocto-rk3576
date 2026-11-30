/*
 * control.c - 健康状态与统计
 */
#define _GNU_SOURCE
#include "control.h"
#include "agent.h"

#include <stdio.h>

static void write_text_file(const char *path, const char *text)
{
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static void *control_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    uint64_t last_stat = va_now_ms();

    while (!a->quit) {
        char buf[1024];
        va_state st = va_get_state(a);
        snprintf(buf, sizeof(buf),
                 "state=%s\n"
                 "awake=%d\n"
                 "uptime_ms=%llu\n"
                 "asr=%llu\n"
                 "kws=%llu\n"
                 "cmd=%llu\n"
                 "llm=%llu\n"
                 "llm_fail=%llu\n"
                 "tts=%llu\n"
                 "uplink_frames=%llu\n"
                 "downlink_frames=%llu\n"
                 "uplink_lost=%llu\n"
                 "downlink_overrun=%llu\n"
                 "last_text=%s\n"
                 "last_intent=%s\n",
                 va_state_name(st), a->awake,
                 (unsigned long long)(va_now_ms() - a->started_ms),
                 (unsigned long long)a->asr_count,
                 (unsigned long long)a->kws_count,
                 (unsigned long long)a->cmd_count,
                 (unsigned long long)a->llm_count,
                 (unsigned long long)a->llm_fail,
                 (unsigned long long)a->tts_count,
                 (unsigned long long)a->uplink_frames,
                 (unsigned long long)a->downlink_frames,
                 (unsigned long long)a->uplink_lost,
                 (unsigned long long)a->downlink.overrun,
                 a->last_text, a->last_intent);
        write_text_file(a->cfg.health_file, buf);
        write_text_file(a->cfg.state_file, va_state_name(st));

        uint64_t now = va_now_ms();
        if (now - last_stat >= 30000) {
            last_stat = now;
            LOGI("统计: state=%s up=%llu down=%llu lost=%llu asr=%llu "
                 "kws=%llu cmd=%llu llm=%llu(fail %llu) tts=%llu",
                 va_state_name(st),
                 (unsigned long long)a->uplink_frames,
                 (unsigned long long)a->downlink_frames,
                 (unsigned long long)a->uplink_lost,
                 (unsigned long long)a->asr_count,
                 (unsigned long long)a->kws_count,
                 (unsigned long long)a->cmd_count,
                 (unsigned long long)a->llm_count,
                 (unsigned long long)a->llm_fail,
                 (unsigned long long)a->tts_count);
        }

        for (int i = 0; i < 10 && !a->quit; i++) va_sleep_ms(100);
    }
    return NULL;
}

int va_control_start(va_agent *a)
{
    if (!a) return -1;
    if (pthread_create(&a->control_th, NULL, control_thread, a) != 0) {
        LOGE("control 线程创建失败");
        return -1;
    }
    a->control_started = 1;
    return 0;
}

void va_control_stop(va_agent *a)
{
    if (!a || !a->control_started) return;
    pthread_join(a->control_th, NULL);
    a->control_started = 0;
}
