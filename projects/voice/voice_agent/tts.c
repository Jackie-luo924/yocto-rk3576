/*
 * tts.c - 外部 TTS 进程与播放队列
 */
#define _GNU_SOURCE
#include "tts.h"
#include "resample.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int tts_run_once(va_tts *t, const char *text)
{
    int pin[2], pout[2];
    if (pipe(pin) < 0) return -1;
    if (pipe(pout) < 0) {
        close(pin[0]); close(pin[1]);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pin[0]); close(pin[1]);
        close(pout[0]); close(pout[1]);
        return -1;
    }
    if (pid == 0) {
        dup2(pin[0], STDIN_FILENO);
        dup2(pout[1], STDOUT_FILENO);
        close(pin[0]); close(pin[1]);
        close(pout[0]); close(pout[1]);
        execl("/bin/sh", "sh", "-c", t->cmd, (char *)NULL);
        _exit(127);
    }

    close(pin[0]);
    close(pout[1]);

    /* 写文本（通常远小于管道缓冲） */
    size_t left = strlen(text);
    const char *p = text;
    while (left > 0) {
        ssize_t n = write(pin[1], p, left);
        if (n > 0) {
            p += n;
            left -= (size_t)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
            continue;
        } else {
            break;
        }
    }
    close(pin[1]);

    int fl = fcntl(pout[0], F_GETFL, 0);
    fcntl(pout[0], F_SETFL, fl | O_NONBLOCK);

    uint64_t deadline = va_now_ms() + (uint64_t)t->timeout_ms;
    uint8_t inbuf[4096];
    int16_t in_pcm[2048];
    int have_carry = 0;
    uint8_t carry = 0;
    int16_t prev = 0;
    uint64_t total_in = 0;
    uint32_t out_frames_max = 2048 * 3;
    int16_t *out_pcm = (int16_t *)malloc((size_t)out_frames_max * 2 *
                                         sizeof(int16_t));
    if (!out_pcm) {
        close(pout[0]);
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        return -1;
    }

    int timed_out = 0;
    for (;;) {
        if (va_now_ms() >= deadline) {
            timed_out = 1;
            break;
        }
        struct pollfd pfd = { .fd = pout[0], .events = POLLIN };
        int pr = poll(&pfd, 1, 100);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;

        ssize_t n = read(pout[0], inbuf, sizeof(inbuf));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                continue;
            break;
        }

        size_t bytes = (size_t)n;
        size_t off = 0;
        if (have_carry) {
            in_pcm[0] = (int16_t)((uint16_t)carry |
                                  ((uint16_t)inbuf[0] << 8));
            off = 1;
        }

        size_t nframes = (bytes - off) / 2;
        if (nframes > sizeof(in_pcm) / sizeof(in_pcm[0])) nframes = 2048;
        for (size_t i = 0; i < nframes; i++) {
            size_t b = off + i * 2;
            in_pcm[i] = (int16_t)((uint16_t)inbuf[b] |
                                  ((uint16_t)inbuf[b + 1] << 8));
        }
        size_t consumed = off + nframes * 2;
        have_carry = (consumed < bytes);
        if (have_carry) carry = inbuf[bytes - 1];

        if (nframes > 0) {
            uint32_t out_frames = va_resample_16k_to_48k_stereo(
                in_pcm, (uint32_t)nframes, out_pcm, out_frames_max, &prev);
            uint32_t wrote = va_pcm_ring_write_wait(
                t->downlink, out_pcm, out_frames, 2000);
            if (wrote < out_frames) {
                LOGW("TTS 下行缓冲写入不足: %u/%u 帧", wrote, out_frames);
            }
            total_in += nframes;
        }
    }
    free(out_pcm);
    close(pout[0]);

    int status = 0;
    int exited = 0;
    for (int i = 0; i < 100; i++) {
        if (waitpid(pid, &status, WNOHANG) == pid) {
            exited = 1;
            break;
        }
        va_sleep_ms(10);
    }
    if (!exited) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        timed_out = 1;
    }

    if (timed_out) {
        LOGE("TTS 超时(%dms): \"%s\"", t->timeout_ms, text);
        return -1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        LOGE("TTS 进程失败 status=%d cmd=%s", status, t->cmd);
        return -1;
    }

    /* 等待下行缓冲排空（最多 5s），保证 SPEAKING 覆盖实际播放时间 */
    if (total_in > 0) {
        uint64_t until = va_now_ms() + 5000;
        while (va_pcm_ring_avail(t->downlink) > (uint32_t)(t->out_rate / 100) &&
               va_now_ms() < until) {
            va_sleep_ms(10);
        }
    }

    LOGD("TTS 完成: \"%s\" 输入 %llu 帧", text, (unsigned long long)total_in);
    return 0;
}

static void *tts_thread(void *arg)
{
    va_tts *t = (va_tts *)arg;

    pthread_mutex_lock(&t->lock);
    while (t->running) {
        while (t->running && t->qcount == 0) {
            pthread_cond_wait(&t->cond, &t->lock);
        }
        if (!t->running) break;

        char text[VA_TEXT_MAX];
        snprintf(text, sizeof(text), "%s", t->queue[t->qh]);
        t->qh = (t->qh + 1) % VA_TTS_QMAX;
        t->qcount--;
        t->worker_active = 1;
        pthread_mutex_unlock(&t->lock);

        tts_run_once(t, text);

        pthread_mutex_lock(&t->lock);
        t->worker_active = 0;
        t->synth_count++;
        pthread_cond_broadcast(&t->cond);
    }
    pthread_mutex_unlock(&t->lock);
    return NULL;
}

int va_tts_init(va_tts *t, const va_config *cfg, va_pcm_ring *downlink)
{
    memset(t, 0, sizeof(*t));
    snprintf(t->cmd, sizeof(t->cmd), "%s", cfg->tts_cmd);
    t->timeout_ms = cfg->tts_timeout_ms > 0 ? cfg->tts_timeout_ms : 8000;
    t->out_rate = cfg->downlink_rate;
    t->out_ch = cfg->downlink_ch;
    t->downlink = downlink;
    pthread_mutex_init(&t->lock, NULL);
    pthread_cond_init(&t->cond, NULL);

    if (!t->cmd[0]) {
        LOGW("未配置 voice.tts.cmd，TTS 不可用");
    }
    return 0;
}

int va_tts_start(va_tts *t)
{
    if (!t->cmd[0]) return -1;
    t->running = 1;
    t->started = 1;
    if (pthread_create(&t->th, NULL, tts_thread, t) != 0) {
        t->running = 0;
        t->started = 0;
        return -1;
    }
    return 0;
}

void va_tts_stop(va_tts *t)
{
    if (!t->started) return;
    pthread_mutex_lock(&t->lock);
    t->running = 0;
    pthread_cond_broadcast(&t->cond);
    pthread_mutex_unlock(&t->lock);
    pthread_join(t->th, NULL);
    t->started = 0;
    pthread_mutex_destroy(&t->lock);
    pthread_cond_destroy(&t->cond);
}

int va_tts_speak(va_tts *t, const char *text)
{
    if (!t || !text || !text[0] || !t->cmd[0]) return -1;

    uint64_t deadline = va_now_ms() + 500;
    pthread_mutex_lock(&t->lock);
    while (t->running && t->qcount >= VA_TTS_QMAX) {
        uint64_t now = va_now_ms();
        if (now >= deadline) break;
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 100 * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&t->cond, &t->lock, &ts);
    }
    if (!t->running || t->qcount >= VA_TTS_QMAX) {
        pthread_mutex_unlock(&t->lock);
        LOGW("TTS 队列已满，丢弃: \"%s\"", text);
        return -1;
    }

    snprintf(t->queue[t->qt], sizeof(t->queue[t->qt]), "%s", text);
    t->qt = (t->qt + 1) % VA_TTS_QMAX;
    t->qcount++;
    pthread_cond_signal(&t->cond);
    pthread_mutex_unlock(&t->lock);
    return 0;
}

int va_tts_busy(va_tts *t)
{
    if (!t) return 0;
    pthread_mutex_lock(&t->lock);
    int busy = (t->qcount > 0) || t->worker_active;
    pthread_mutex_unlock(&t->lock);
    return busy;
}
