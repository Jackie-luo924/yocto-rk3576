/*
 * agent.h - voice_agent 全局上下文
 */
#ifndef VA_AGENT_H
#define VA_AGENT_H

#include <stdint.h>
#include <pthread.h>

#include "config.h"
#include "pcm_ring.h"
#include "vad.h"
#include "kws.h"
#include "asr.h"
#include "tts.h"

typedef enum {
    VA_STATE_IDLE = 0,
    VA_STATE_WAKING,
    VA_STATE_LISTENING,
    VA_STATE_RECOGNIZING,
    VA_STATE_THINKING,
    VA_STATE_SPEAKING,
    VA_STATE_DEGRADED,
} va_state;

#define VA_CTX_MAX 10

typedef struct {
    char role[16];
    char content[VA_TEXT_MAX];
} va_chat_msg;

typedef struct va_agent {
    va_config   cfg;

    va_pcm_ring uplink;
    va_pcm_ring downlink;
    va_vad      vad;
    va_kws      kws;
    va_asr      asr;
    va_tts      tts;

    pthread_mutex_t lock;
    va_state state;
    uint64_t state_since_ms;

    int      awake;
    uint64_t awake_deadline_ms;
    int      prompt_pending;
    uint64_t prompt_due_ms;
    uint64_t wake_cooldown_until_ms;

    va_chat_msg ctx[VA_CTX_MAX];
    int ctx_count;
    int ctx_head;

    char session_id[32];
    char last_text[VA_TEXT_MAX];
    char last_intent[64];

    pthread_t audio_up_th;
    pthread_t audio_down_th;
    pthread_t dialog_th;
    pthread_t control_th;
    int audio_started;
    volatile int uplink_ready;    /* 0 启动中, 1 就绪, -1 失败 */
    volatile int downlink_ready;
    int dialog_started;
    int control_started;

    volatile int quit;
    uint64_t started_ms;

    uint64_t uplink_frames;
    uint64_t downlink_frames;
    uint64_t uplink_lost;
    uint64_t asr_count;
    uint64_t kws_count;
    uint64_t cmd_count;
    uint64_t llm_count;
    uint64_t llm_fail;
    uint64_t tts_count;
} va_agent;

extern va_agent g_agent;

void va_set_state(va_agent *a, va_state st);
va_state va_get_state(va_agent *a);
const char *va_state_name(va_state st);

void va_ctx_add(va_agent *a, const char *role, const char *content);
int  va_ctx_build_json(va_agent *a, char *out, size_t cap);

#endif /* VA_AGENT_H */
