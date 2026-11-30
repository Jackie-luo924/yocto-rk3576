/*
 * asr.c - 外部 ASR 进程封装（每段语音一次调用）
 */
#define _GNU_SOURCE
#include "asr.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)((v >> 24) & 0xff);
}

static int write_wav(const char *path, const int16_t *pcm, uint32_t frames,
                     uint32_t rate)
{
    uint8_t hdr[44];
    uint32_t data_bytes = frames * 2;

    memcpy(hdr + 0, "RIFF", 4);
    put_le32(hdr + 4, 36 + data_bytes);
    memcpy(hdr + 8, "WAVE", 4);
    memcpy(hdr + 12, "fmt ", 4);
    put_le32(hdr + 16, 16);
    put_le16(hdr + 20, 1);              /* PCM */
    put_le16(hdr + 22, 1);              /* mono */
    put_le32(hdr + 24, rate);
    put_le32(hdr + 28, rate * 2);       /* byte rate */
    put_le16(hdr + 32, 2);              /* block align */
    put_le16(hdr + 34, 16);             /* bits */
    memcpy(hdr + 36, "data", 4);
    put_le32(hdr + 40, data_bytes);

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;

    ssize_t n = write(fd, hdr, sizeof(hdr));
    if (n == (ssize_t)sizeof(hdr) && data_bytes > 0) {
        const uint8_t *p = (const uint8_t *)pcm;
        size_t left = data_bytes;
        while (left > 0) {
            ssize_t w = write(fd, p, left);
            if (w <= 0) break;
            p += w;
            left -= (size_t)w;
        }
    }
    close(fd);
    return 0;
}

int va_asr_init(va_asr *a, const char *cmd, int timeout_ms)
{
    memset(a, 0, sizeof(*a));
    snprintf(a->cmd, sizeof(a->cmd), "%s", cmd ? cmd : "");
    a->timeout_ms = timeout_ms > 0 ? timeout_ms : 5000;
    return 0;
}

void va_asr_free(va_asr *a)
{
    (void)a;
}

int va_asr_transcribe(va_asr *a, const int16_t *pcm, uint32_t frames,
                      uint32_t rate, char *out, size_t out_cap)
{
    if (!a || !a->cmd[0] || !out || out_cap == 0) return -1;
    out[0] = '\0';

    char path[] = "/tmp/va_asr_XXXXXX";
    int tfd = mkstemp(path);
    if (tfd < 0) {
        LOGE("ASR 临时文件创建失败: %s", strerror(errno));
        return -1;
    }
    close(tfd);

    if (write_wav(path, pcm, frames, rate) < 0) {
        LOGE("ASR 临时 WAV 写入失败: %s", strerror(errno));
        unlink(path);
        return -1;
    }

    int pout[2];
    if (pipe(pout) < 0) {
        unlink(path);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(pout[0]); close(pout[1]);
        unlink(path);
        return -1;
    }
    if (pid == 0) {
        int fin = open(path, O_RDONLY);
        if (fin < 0) _exit(126);
        dup2(fin, STDIN_FILENO);
        dup2(pout[1], STDOUT_FILENO);
        close(fin);
        close(pout[0]);
        close(pout[1]);
        execl("/bin/sh", "sh", "-c", a->cmd, (char *)NULL);
        _exit(127);
    }

    close(pout[1]);
    int fl = fcntl(pout[0], F_GETFL, 0);
    fcntl(pout[0], F_SETFL, fl | O_NONBLOCK);

    uint64_t deadline = va_now_ms() + (uint64_t)a->timeout_ms;
    size_t used = 0;
    int timed_out = 0;

    for (;;) {
        if (va_now_ms() >= deadline) {
            timed_out = 1;
            break;
        }
        struct pollfd pfd = { .fd = pout[0], .events = POLLIN };
        int pr = poll(&pfd, 1, 50);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;

        char buf[512];
        ssize_t n = read(pout[0], buf, sizeof(buf));
        if (n > 0) {
            size_t copy = (size_t)n;
            if (used + copy >= out_cap) copy = out_cap - 1 - used;
            if (copy > 0) {
                memcpy(out + used, buf, copy);
                used += copy;
            }
        } else if (n == 0) {
            break;
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            break;
        }
    }
    close(pout[0]);

    int status = 0;
    int exited = 0;
    for (int i = 0; i < 100; i++) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) {
            exited = 1;
            break;
        }
        if (timed_out && i == 0) break;
        va_sleep_ms(10);
    }
    if (!exited) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        timed_out = 1;
    }

    unlink(path);

    out[used] = '\0';
    va_trim(out);
    /* 只取第一行 */
    char *nl = strchr(out, '\n');
    if (nl) *nl = '\0';
    va_trim(out);

    if (timed_out) {
        LOGE("ASR 超时(%dms) cmd=%s", a->timeout_ms, a->cmd);
        return -1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        LOGE("ASR 进程失败 status=%d cmd=%s", status, a->cmd);
        return -1;
    }
    LOGD("ASR 结果: \"%s\"", out);
    return 0;
}
