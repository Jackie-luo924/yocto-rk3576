/*
 * dialog.c - 唤醒会话、VAD/ASR pipeline、快速命令与 LLM 对话
 *
 * 说明：ASR 与 DIALOG 在同一线程串行执行，保证“同一时刻只有一个识别会话”；
 *       与 SFAD01 §3.1 的 T2/T3 分线程相比，减少了跨线程事件队列与竞态，
 *       对外行为与状态机保持一致。
 */
#define _GNU_SOURCE
#include "dialog.h"
#include "agent.h"
#include "audio_io.h"
#include "intent.h"
#include "json_min.h"
#include "llm_client.h"
#include "vad.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WAKE_PROMPT       "我在，请说"
#define NOT_HEARD_PROMPT  "没听清，请再说一遍"
#define DEGRADED_PROMPT   "我暂时无法回答"
#define CMD_FAILED_PROMPT "执行失败，请检查连接"
#define PROMPT_DELAY_MS   800

static const char *k_system_prompt =
    "你是小型轮式机器人的语音助手。回答简洁口语化，不超过60字。"
    "涉及机器人动作时只输出一个JSON对象，包含 intent、slots、reply、confidence 四个字段；"
    "intent 只能取 robot.stop robot.mode robot.move robot.scan robot.query chat；"
    "纯聊天用 chat，slots 为空；不要输出 Markdown 或多余文字。";

typedef struct {
    const char *kw;
    const char *intent;
    const char *slot_key;
    const char *slot_value;
    const char *reply;
} cmd_rule;

/* 长词在前，避免“停车”被“停”、“停止扫描”被“停止”抢先匹配 */
static const cmd_rule k_rules[] = {
    { "停止扫描", "robot.scan", "enable", "false", "好的，停止扫描" },
    { "紧急停止", "robot.stop", NULL,  NULL,       "已停车" },
    { "停下来",   "robot.stop", NULL,  NULL,       "已停车" },
    { "停车",     "robot.stop", NULL,  NULL,       "已停车" },
    { "停下",     "robot.stop", NULL,  NULL,       "已停车" },
    { "停止",     "robot.stop", NULL,  NULL,       "已停车" },
    { "别动",     "robot.stop", NULL,  NULL,       "已停车" },
    { "停",       "robot.stop", NULL,  NULL,       "已停车" },
    { "前进",     "robot.move", "direction", "forward", "好的，前进" },
    { "向前",     "robot.move", "direction", "forward", "好的，前进" },
    { "后退",     "robot.move", "direction", "backward", "好的，后退" },
    { "向后",     "robot.move", "direction", "backward", "好的，后退" },
    { "左转",     "robot.move", "direction", "left",   "好的，左转" },
    { "向左",     "robot.move", "direction", "left",   "好的，左转" },
    { "右转",     "robot.move", "direction", "right",  "好的，右转" },
    { "向右",     "robot.move", "direction", "right",  "好的，右转" },
    { "开始巡航", "robot.mode", "mode", "cruise", "好的，开始自动巡航" },
    { "自动巡航", "robot.mode", "mode", "cruise", "好的，开始自动巡航" },
    { "巡航模式", "robot.mode", "mode", "cruise", "好的，开始自动巡航" },
    { "手动模式", "robot.mode", "mode", "manual", "好的，切换为手动模式" },
    { "自动模式", "robot.mode", "mode", "auto",   "好的，切换为自动模式" },
    { "待机模式", "robot.mode", "mode", "idle",   "好的，进入待机模式" },
    { "开始扫描", "robot.scan", "enable", "true", "好的，开始扫描" },
};

static void speak(va_agent *a, const char *text)
{
    if (!text || !text[0]) return;
    LOGI("播报: %s", text);
    va_set_state(a, VA_STATE_SPEAKING);
    a->tts_count++;
    if (va_tts_speak(&a->tts, text) < 0)
        va_set_state(a, a->awake ? VA_STATE_WAKING : VA_STATE_IDLE);
}

static void refresh_awake(va_agent *a)
{
    a->awake = 1;
    a->awake_deadline_ms = va_now_ms() + (uint64_t)a->cfg.kws_followup_ms;
}

static const cmd_rule *match_rule(const char *text)
{
    for (size_t i = 0; i < sizeof(k_rules) / sizeof(k_rules[0]); i++) {
        if (strstr(text, k_rules[i].kw)) return &k_rules[i];
    }
    return NULL;
}

static int dispatch_intent(va_agent *a, const va_intent *it)
{
    a->cmd_count++;
    snprintf(a->last_intent, sizeof(a->last_intent), "%s", it->intent);
    return va_intent_dispatch(&a->cfg, it, a->cfg.intent_timeout_ms);
}

/* 快速命令：规则命中后跳过 LLM */
static void handle_quick_command(va_agent *a, const cmd_rule *r)
{
    va_intent it;
    memset(&it, 0, sizeof(it));
    snprintf(it.intent, sizeof(it.intent), "%s", r->intent);
    it.confidence = 0.98f;
    va_intent_new_trace(it.trace_id, sizeof(it.trace_id));
    snprintf(it.reply, sizeof(it.reply), "%s", r->reply ? r->reply : "好的");
    if (r->slot_key) {
        snprintf(it.slots[0][0], VA_SLOT_STR, "%s", r->slot_key);
        snprintf(it.slots[0][1], VA_SLOT_STR, "%s", r->slot_value);
        it.slot_count = 1;
    }

    LOGI("快速命令: %s -> %s", a->last_text, it.intent);
    if (dispatch_intent(a, &it) == 0) {
        speak(a, it.reply);
    } else {
        speak(a, CMD_FAILED_PROMPT);
    }
}

/* ---------------- LLM 流式对话 ---------------- */

typedef struct {
    va_agent *a;
    char  buf[8192];
    size_t len;
    int   stream_ok;     /* intent 已判定为 chat，可流式播报 reply */
    size_t emitted;      /* 已送 TTS 的 reply 解码字节数 */
    int   first_delta_ms;
    uint64_t t0;
} llm_acc;

static int json_reply_decoded(const char *buf, char *out, size_t cap)
{
    const char *p = strstr(buf, "\"reply\"");
    if (!p) return 0;
    p = strchr(p + 7, ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return 0;
    p++;

    char raw[4096];
    size_t n = 0;
    while (*p && *p != '"') {
        if (n + 7 >= sizeof(raw)) break;
        if (*p == '\\') {
            if (!p[1]) break;
            if (p[1] == 'u') {
                if (strlen(p + 2) < 4) break;
                for (int k = 0; k < 6; k++) raw[n++] = p[k];
                p += 6;
            } else {
                raw[n++] = *p++;
                raw[n++] = *p++;
            }
        } else {
            raw[n++] = *p++;
        }
    }
    raw[n] = '\0';
    return va_json_unescape(raw, n, out, cap);
}

/* 返回句末标点在 UTF-8 中的字节数（0 表示不是句末） */
static int sentence_end_len(const char *s, size_t len, size_t i)
{
    char c = s[i];
    if (c == '\n' || c == '!' || c == '?' || c == ';' || c == '.') return 1;
    if (i + 2 < len) {
        const unsigned char *u = (const unsigned char *)(s + i);
        if (u[0] == 0xE3 && u[1] == 0x80 && u[2] == 0x82) return 3; /* 。 */
        if (u[0] == 0xEF && u[1] == 0xBC &&
            (u[2] == 0x81 || u[2] == 0x9F || u[2] == 0x9B)) return 3; /* ！？； */
    }
    return 0;
}

static void maybe_emit_reply(llm_acc *acc)
{
    char decoded[2048];
    int len = json_reply_decoded(acc->buf, decoded, sizeof(decoded));
    if (len <= (int)acc->emitted) return;

    size_t start = acc->emitted;
    size_t end = start;
    for (int i = (int)start; i < len; i++) {
        int el = sentence_end_len(decoded, (size_t)len, (size_t)i);
        if (el > 0) {
            end = (size_t)i + (size_t)el;
            break;
        }
    }
    if (end <= start) return;

    char chunk[512];
    size_t n = end - start;
    if (n >= sizeof(chunk)) n = sizeof(chunk) - 1;
    memcpy(chunk, decoded + start, n);
    chunk[n] = '\0';
    va_trim(chunk);
    if (chunk[0]) speak(acc->a, chunk);
    acc->emitted = end;
}

static void flush_reply(llm_acc *acc)
{
    char decoded[2048];
    int len = json_reply_decoded(acc->buf, decoded, sizeof(decoded));
    if (len <= (int)acc->emitted) return;

    char chunk[512];
    size_t n = (size_t)len - acc->emitted;
    if (n >= sizeof(chunk)) n = sizeof(chunk) - 1;
    memcpy(chunk, decoded + acc->emitted, n);
    chunk[n] = '\0';
    va_trim(chunk);
    if (chunk[0]) speak(acc->a, chunk);
    acc->emitted = (size_t)len;
}

static void on_llm_delta(const char *delta, void *user)
{
    llm_acc *acc = (llm_acc *)user;
    if (!delta) return;

    if (acc->first_delta_ms == 0)
        acc->first_delta_ms = (int)(va_now_ms() - acc->t0);

    size_t n = strlen(delta);
    if (acc->len + n >= sizeof(acc->buf)) n = sizeof(acc->buf) - 1 - acc->len;
    memcpy(acc->buf + acc->len, delta, n);
    acc->len += n;
    acc->buf[acc->len] = '\0';

    if (!acc->stream_ok) {
        char intent[64];
        if (va_json_get_string(acc->buf, "intent", intent, sizeof(intent)) == 0 &&
            !strcmp(intent, "chat")) {
            acc->stream_ok = 1;
        }
    }
    if (acc->stream_ok) maybe_emit_reply(acc);
}

static void llm_converse(va_agent *a, const char *text)
{
    va_ctx_add(a, "user", text);

    char *ctx_json = (char *)malloc(16384);
    char *msgs = (char *)malloc(24576);
    if (!ctx_json || !msgs) {
        free(ctx_json);
        free(msgs);
        va_set_state(a, VA_STATE_DEGRADED);
        speak(a, DEGRADED_PROMPT);
        return;
    }

    va_ctx_build_json(a, ctx_json, 16384);
    snprintf(msgs, 24576,
             "[{\"role\":\"system\",\"content\":\"%s\"}%s%s]",
             k_system_prompt, ctx_json[0] ? "," : "", ctx_json);

    llm_acc acc;
    memset(&acc, 0, sizeof(acc));
    acc.a = a;
    acc.t0 = va_now_ms();

    va_set_state(a, VA_STATE_THINKING);
    int rc = va_llm_chat_stream(&a->cfg, msgs, on_llm_delta, &acc);
    a->llm_count++;

    if (rc < 0 || acc.len == 0) {
        a->llm_fail++;
        LOGE("LLM 失败，进入降级（仅命令）");
        va_set_state(a, VA_STATE_DEGRADED);
        speak(a, DEGRADED_PROMPT);
        free(ctx_json);
        free(msgs);
        return;
    }

    LOGI("LLM 完成: %llu ms（首包 %d ms, %zu 字节）",
         (unsigned long long)(va_now_ms() - acc.t0),
         acc.first_delta_ms, acc.len);

    va_intent it;
    int parsed = (va_intent_parse(acc.buf, &it) == 0) &&
                 va_intent_whitelisted(it.intent);

    if (parsed && va_intent_is_action(it.intent)) {
        if (it.confidence >= a->cfg.intent_min_confidence) {
            int ok = dispatch_intent(a, &it);
            if (acc.stream_ok) flush_reply(&acc);
            if (ok == 0) {
                if (it.reply[0] && !acc.emitted) speak(a, it.reply);
            } else {
                speak(a, CMD_FAILED_PROMPT);
            }
        } else {
            LOGW("意图置信度不足 %.2f: %s", it.confidence, it.intent);
            speak(a, "请再说一遍确认");
        }
    } else if (parsed) {
        if (acc.stream_ok) {
            flush_reply(&acc);
        } else if (it.reply[0]) {
            speak(a, it.reply);
        } else {
            speak(a, "好的");
        }
    } else {
        /* 非 JSON 或非白名单：只播报，不执行任何动作 */
        char plain[512];
        snprintf(plain, sizeof(plain), "%.500s", acc.buf);
        va_trim(plain);
        if (plain[0] && plain[0] != '{') {
            speak(a, plain);
        } else {
            speak(a, DEGRADED_PROMPT);
        }
    }

    if (it.reply[0])
        va_ctx_add(a, "assistant", it.reply);

    free(ctx_json);
    free(msgs);
}

/* ---------------- pipeline ---------------- */

static void process_segment(va_agent *a, int16_t *seg, uint32_t frames)
{
    a->prompt_pending = 0;
    va_set_state(a, VA_STATE_RECOGNIZING);

    if (!a->asr.cmd[0]) {
        LOGW("未配置 ASR，忽略语音段");
        va_set_state(a, a->awake ? VA_STATE_WAKING : VA_STATE_IDLE);
        return;
    }

    char text[VA_TEXT_MAX];
    uint64_t t0 = va_now_ms();
    if (va_asr_transcribe(&a->asr, seg, frames, (uint32_t)a->cfg.uplink_rate,
                          text, sizeof(text)) < 0) {
        if (a->awake) speak(a, NOT_HEARD_PROMPT);
        else va_set_state(a, VA_STATE_IDLE);
        return;
    }
    a->asr_count++;

    if (!text[0]) {
        LOGW("ASR 空结果");
        if (a->awake) speak(a, NOT_HEARD_PROMPT);
        else va_set_state(a, VA_STATE_IDLE);
        return;
    }

    snprintf(a->last_text, sizeof(a->last_text), "%s", text);
    LOGI("ASR: \"%s\" (%llu ms, %u 帧)", text,
         (unsigned long long)(va_now_ms() - t0), frames);

    if (a->kws.mode == VA_KWS_MODE_OFF) {
        a->awake = 1;
        a->awake_deadline_ms = va_now_ms() + (uint64_t)a->cfg.kws_followup_ms;
    }

    va_kws_event ev;
    if (a->kws.mode != VA_KWS_MODE_OFF &&
        va_kws_match_text(&a->kws, text, &ev)) {
        a->kws_count++;
        refresh_awake(a);
        LOGI("唤醒命中(ASR): \"%s\" score=%.2f", ev.keyword, ev.score);
        if (ev.remainder[0]) {
            LOGI("同句命令: \"%s\"", ev.remainder);
            const cmd_rule *r = match_rule(ev.remainder);
            if (r) {
                handle_quick_command(a, r);
            } else {
                va_set_state(a, VA_STATE_THINKING);
                llm_converse(a, ev.remainder);
            }
            return;
        }
        speak(a, WAKE_PROMPT);
        return;
    }

    if (!a->awake) {
        LOGI("未唤醒，忽略: \"%s\"", text);
        va_set_state(a, VA_STATE_IDLE);
        return;
    }

    refresh_awake(a);
    const cmd_rule *r = match_rule(text);
    if (r) {
        handle_quick_command(a, r);
        return;
    }
    llm_converse(a, text);
}

static void handle_kws_event(va_agent *a, const va_kws_event *ev)
{
    uint64_t now = va_now_ms();
    if (ev->type != 1) return;
    if (now < a->wake_cooldown_until_ms) return;

    a->kws_count++;
    refresh_awake(a);
    a->wake_cooldown_until_ms = now + (uint64_t)a->cfg.kws_cooldown_ms;

    LOGI("唤醒命中(KWS): \"%s\" score=%.2f", ev->keyword, ev->score);
    if (ev->remainder[0]) {
        const cmd_rule *r = match_rule(ev->remainder);
        if (r) handle_quick_command(a, r);
        else {
            va_set_state(a, VA_STATE_THINKING);
            llm_converse(a, ev->remainder);
        }
        return;
    }

    /* 仅唤醒：稍等片刻看是否有同句命令，再播报提示 */
    va_set_state(a, VA_STATE_WAKING);
    a->prompt_pending = 1;
    a->prompt_due_ms = now + PROMPT_DELAY_MS;
}

static void *dialog_thread(void *arg)
{
    va_agent *a = (va_agent *)arg;
    int16_t chunk[160];
    int16_t *seg = NULL;
    uint32_t seg_frames = 0;
    uint64_t seg_start = 0;

    LOGI("pipeline 线程启动");

    while (!a->quit) {
        if (va_tts_busy(&a->tts)) {
            /* 半双工：播放期间丢弃上行，避免自问自答 */
            while (va_pcm_ring_read(&a->uplink, chunk, 160) > 0) { }
            if (va_get_state(a) == VA_STATE_SPEAKING &&
                !va_tts_busy(&a->tts)) {
                va_vad_reset(&a->vad);
                if (a->awake && va_now_ms() < a->awake_deadline_ms)
                    va_set_state(a, VA_STATE_WAKING);
                else {
                    a->awake = 0;
                    va_set_state(a, VA_STATE_IDLE);
                }
            }
            va_sleep_ms(5);
            continue;
        }

        if (va_get_state(a) == VA_STATE_SPEAKING) {
            va_vad_reset(&a->vad);
            if (a->awake && va_now_ms() < a->awake_deadline_ms)
                va_set_state(a, VA_STATE_WAKING);
            else {
                a->awake = 0;
                va_set_state(a, VA_STATE_IDLE);
            }
        }

        uint64_t now = va_now_ms();
        if (a->awake && now >= a->awake_deadline_ms) {
            a->awake = 0;
            if (va_get_state(a) == VA_STATE_WAKING)
                va_set_state(a, VA_STATE_IDLE);
            LOGI("唤醒会话超时，回到 IDLE");
        }

        if (a->prompt_pending && now >= a->prompt_due_ms &&
            !a->vad.in_speech) {
            a->prompt_pending = 0;
            speak(a, WAKE_PROMPT);
            continue;
        }

        uint32_t n = va_pcm_ring_read(&a->uplink, chunk, 160);
        if (n == 0) {
            va_sleep_ms(5);
            continue;
        }

        if (a->kws.mode == VA_KWS_MODE_ENGINE && a->kws.engine_ok) {
            va_kws_engine_feed(&a->kws, chunk, n);
            va_kws_event ev;
            int r;
            while ((r = va_kws_engine_poll(&a->kws, &ev)) == 1)
                handle_kws_event(a, &ev);
            if (r < 0) {
                LOGW("KWS 引擎失效，后续使用 ASR 文本匹配唤醒");
                a->kws.mode = VA_KWS_MODE_ASR;
            }
        }

        int r = va_vad_feed(&a->vad, chunk, n, &seg, &seg_frames, &seg_start);
        if (r == 1) {
            va_set_state(a, VA_STATE_LISTENING);
        } else if (r == 2) {
            (void)seg_start;
            process_segment(a, seg, seg_frames);
            va_vad_reset(&a->vad);
        }
    }

    LOGI("pipeline 线程退出");
    return NULL;
}

int va_dialog_start(va_agent *a)
{
    if (!a) return -1;
    snprintf(a->session_id, sizeof(a->session_id), "%08x",
             (unsigned)(va_now_ms() & 0xffffffffu));
    if (pthread_create(&a->dialog_th, NULL, dialog_thread, a) != 0) {
        LOGE("pipeline 线程创建失败");
        return -1;
    }
    a->dialog_started = 1;
    return 0;
}

void va_dialog_stop(va_agent *a)
{
    if (!a || !a->dialog_started) return;
    pthread_join(a->dialog_th, NULL);
    a->dialog_started = 0;
}
