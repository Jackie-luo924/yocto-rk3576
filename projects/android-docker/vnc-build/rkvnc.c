/*
 * rkvnc - RK3576 无显示设备的 VNC 服务端（Android 14）
 *
 * 设计要点：
 *   - 截屏：直接调用系统 /system/bin/screencap（root 运行时无需 MediaProjection 授权）
 *   - 输入：调用 /system/bin/input（tap/swipe/keyevent），规避 uinput 设备无法关联显示的问题
 *   - 协议：libvncserver（RFB 3.8，支持 VNC 密码认证、zlib/tight 压缩）
 *   - 运行：root + permissive 域，端口默认 5900
 *
 * 用法：rkvnc [-p 端口] [-w 密码] [-s 缩放因子] [-f 帧率] [-d]
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <pthread.h>
#include <sys/wait.h>
#include <stdint.h>
#include <stdarg.h>
#include <rfb/rfb.h>
#include <rfb/keysym.h>

static rfbScreenInfoPtr g_screen;
static unsigned char *g_full;      /* 原始帧缓冲 sw*sh*4 */
static int g_sw, g_sh;             /* 屏幕原始分辨率 */
static int g_scale = 2;            /* 缩放因子（2 => 600x960） */
static int g_fps = 4;
static int g_debug = 0;
static volatile int g_run = 1;

static void logmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}

/* ---------- 执行 /system/bin/input ---------- */
static void run_input(char *const argv[])
{
    pid_t p = fork();
    if (p == 0) {
        /* 脱离会话，避免随 adb/init 的进程组被清理 */
        execv("/system/bin/input", argv);
        _exit(127);
    }
}

static void do_tap(int x, int y)
{
    char sx[16], sy[16];
    snprintf(sx, sizeof(sx), "%d", x);
    snprintf(sy, sizeof(sy), "%d", y);
    char *argv[] = { "input", "tap", sx, sy, NULL };
    if (g_debug) logmsg("tap %d %d", x, y);
    run_input(argv);
}

static void do_swipe(int x1, int y1, int x2, int y2)
{
    char a[16], b[16], c[16], d[16];
    snprintf(a, sizeof(a), "%d", x1);
    snprintf(b, sizeof(b), "%d", y1);
    snprintf(c, sizeof(c), "%d", x2);
    snprintf(d, sizeof(d), "%d", y2);
    char *argv[] = { "input", "swipe", a, b, c, d, "250", NULL };
    if (g_debug) logmsg("swipe %d %d -> %d %d", x1, y1, x2, y2);
    run_input(argv);
}

static void do_keycode(int kc)
{
    char k[16];
    snprintf(k, sizeof(k), "%d", kc);
    char *argv[] = { "input", "keyevent", k, NULL };
    if (g_debug) logmsg("keyevent %d", kc);
    run_input(argv);
}

/* ---------- X11 keysym -> Android KeyEvent ---------- */
static int keysym2keycode(rfbKeySym k)
{
    if (k >= '0' && k <= '9') return 7 + (int)(k - '0');       /* KEYCODE_0..9 */
    if (k >= 'a' && k <= 'z') return 29 + (int)(k - 'a');      /* KEYCODE_A..Z */
    if (k >= 'A' && k <= 'Z') return 29 + (int)(k - 'A');
    switch (k) {
    case XK_Return:      return 66;
    case XK_BackSpace:   return 67;
    case XK_Tab:         return 61;
    case XK_Escape:      return 111;
    case XK_Delete:      return 112;
    case XK_space:       return 62;
    case XK_Left:        return 21;
    case XK_Up:          return 19;
    case XK_Right:       return 22;
    case XK_Down:        return 20;
    case XK_Home:        return 122;
    case XK_End:         return 123;
    case XK_Page_Up:     return 92;
    case XK_Page_Down:   return 93;
    case XK_Super_L:
    case XK_Super_R:     return 3;    /* HOME */
    case XK_Menu:        return 82;
    case XK_F1:          return 131;
    case XK_F2:          return 132;
    case XK_F3:          return 133;
    case XK_F4:          return 134;
    case XK_F5:          return 135;
    case XK_F6:          return 136;
    case XK_F7:          return 137;
    case XK_F8:          return 138;
    case XK_F9:          return 139;
    case XK_F10:         return 140;
    case XK_F11:         return 141;
    case XK_F12:         return 142;
    default: break;
    }
    /* 可打印 ASCII 字符：仅支持小写/数字等常见键 */
    if (k > 0x20 && k < 0x7f) {
        if (k == '-') return 69;
        if (k == '=') return 70;
        if (k == '[') return 71;
        if (k == ']') return 72;
        if (k == '\\') return 73;
        if (k == ';') return 74;
        if (k == '\'') return 75;
        if (k == '/') return 76;
        if (k == ',') return 55;
        if (k == '.') return 56;
    }
    return -1;
}

static void on_kbd(rfbBool down, rfbKeySym key, rfbClientPtr cl)
{
    (void)cl;
    if (!down) return;
    switch (key) {  /* 修饰键忽略 */
    case XK_Shift_L: case XK_Shift_R:
    case XK_Control_L: case XK_Control_R:
    case XK_Alt_L: case XK_Alt_R:
    case XK_Meta_L: case XK_Meta_R:
    case XK_Caps_Lock: case XK_Num_Lock:
        return;
    default: break;
    }
    int kc = keysym2keycode(key);
    if (kc > 0) do_keycode(kc);
}

/* ---------- 鼠标/触摸 ---------- */
static int g_down, g_dx, g_dy;

static void on_ptr(int buttonMask, int x, int y, rfbClientPtr cl)
{
    (void)cl;
    int sx = x * g_scale;
    int sy = y * g_scale;
    if (sx < 0) sx = 0; if (sx >= g_sw) sx = g_sw - 1;
    if (sy < 0) sy = 0; if (sy >= g_sh) sy = g_sh - 1;

    if (buttonMask & 1) {                 /* 左键按下/拖动 */
        if (!g_down) { g_down = 1; g_dx = sx; g_dy = sy; }
        return;
    }
    if (g_down) {                         /* 左键释放 */
        g_down = 0;
        int dist = abs(sx - g_dx) + abs(sy - g_dy);
        if (dist < 12 * g_scale)
            do_tap(sx, sy);
        else
            do_swipe(g_dx, g_dy, sx, sy);
        return;
    }
    if (buttonMask & 4) do_keycode(4);    /* 右键 => BACK */
    else if (buttonMask & 2) do_keycode(187); /* 中键 => APP_SWITCH */
}

/* ---------- 截屏 ---------- */
static int screen_size(int *w, int *h)
{
    FILE *fp = popen("/system/bin/wm size", "r");
    if (!fp) return -1;
    char line[128];
    int ok = -1;
    while (fgets(line, sizeof(line), fp)) {
        int a, b;
        if (sscanf(line, "Physical size: %dx%d", &a, &b) == 2) {
            *w = a; *h = b; ok = 0; break;
        }
    }
    pclose(fp);
    return ok;
}

/* 抓一帧并缩放到目标缓冲；目标为 RGBA8888 */
static int capture_frame(unsigned char *dst, int dstw, int dsth)
{
    FILE *fp = popen("/system/bin/screencap", "r");
    if (!fp) return -1;
    uint32_t hdr[3];
    if (fread(hdr, sizeof(hdr), 1, fp) != 1) { pclose(fp); return -1; }
    int w = (int)hdr[0], h = (int)hdr[1], fmt = (int)hdr[2];
    size_t need = (size_t)w * h * 4;
    if (w != g_sw || h != g_sh || (fmt != 1 && fmt != 2)) {
        /* 分辨率或像素格式异常：丢弃本次 */
        pclose(fp);
        return -1;
    }
    if (fread(g_full, 1, need, fp) != need) { pclose(fp); return -1; }
    pclose(fp);

    for (int y = 0; y < dsth; y++) {
        const unsigned char *src = g_full + (size_t)(y * g_scale) * w * 4;
        unsigned char *d = dst + (size_t)y * dstw * 4;
        for (int x = 0; x < dstw; x++) {
            const unsigned char *p = src + (size_t)(x * g_scale) * 4;
            d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = 255;
            d += 4;
        }
    }
    return 0;
}

static void *cap_thread(void *arg)
{
    (void)arg;
    int dw = g_sw / g_scale, dh = g_sh / g_scale;
    while (g_run) {
        /* 没有客户端时不做截屏，节省 CPU */
        if (g_screen && g_screen->clientHead) {
            if (capture_frame((unsigned char *)g_screen->frameBuffer, dw, dh) == 0)
                rfbMarkRectAsModified(g_screen, 0, 0, dw, dh);
        }
        usleep(1000000 / g_fps);
    }
    return NULL;
}

static void on_signal(int sig)
{
    (void)sig;
    g_run = 0;
    if (g_screen) rfbShutdownServer(g_screen, TRUE);
}

int main(int argc, char **argv)
{
    int port = 5900;
    const char *pass = NULL;
    int opt;

    while ((opt = getopt(argc, argv, "p:w:s:f:dh")) != -1) {
        switch (opt) {
        case 'p': port = atoi(optarg); break;
        case 'w': pass = optarg; break;
        case 's': g_scale = atoi(optarg); break;
        case 'f': g_fps = atoi(optarg); break;
        case 'd': g_debug = 1; break;
        default:
            fprintf(stderr,
                "usage: rkvnc [-p port] [-w password] [-s scale] [-f fps] [-d]\n");
            return 1;
        }
    }
    if (g_scale < 1) g_scale = 1;
    if (g_fps < 1) g_fps = 1;
    if (g_fps > 15) g_fps = 15;

    signal(SIGCHLD, SIG_IGN);
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    if (screen_size(&g_sw, &g_sh) < 0) {
        logmsg("rkvnc: 无法获取屏幕尺寸（wm size 失败）");
        return 1;
    }
    int dw = g_sw / g_scale, dh = g_sh / g_scale;
    logmsg("rkvnc: 屏幕 %dx%d, 缩放 %d => %dx%d, %d fps, 端口 %d",
           g_sw, g_sh, g_scale, dw, dh, g_fps, port);

    g_full = malloc((size_t)g_sw * g_sh * 4);
    if (!g_full) { logmsg("rkvnc: 内存不足"); return 1; }

    int ac = 1;
    char *av[] = { (char *)"rkvnc", NULL };
    g_screen = rfbGetScreen(&ac, av, dw, dh, 8, 3, 4);
    if (!g_screen) { logmsg("rkvnc: rfbGetScreen 失败"); return 1; }

    g_screen->frameBuffer = (char *)calloc((size_t)dw * dh * 4, 1);
    if (!g_screen->frameBuffer) { logmsg("rkvnc: 帧缓冲分配失败"); return 1; }

    g_screen->serverFormat.trueColour = TRUE;
    g_screen->serverFormat.bitsPerPixel = 32;
    g_screen->serverFormat.depth = 24;
    g_screen->serverFormat.bigEndian = FALSE;
    g_screen->serverFormat.redShift = 0;
    g_screen->serverFormat.greenShift = 8;
    g_screen->serverFormat.blueShift = 16;
    g_screen->paddedWidthInBytes = dw * 4;
    g_screen->desktopName = "RK3576";
    g_screen->port = port;
    g_screen->ipv6port = 0;
    g_screen->alwaysShared = TRUE;
    g_screen->deferUpdateTime = 1000 / g_fps;
    g_screen->ptrAddEvent = on_ptr;
    g_screen->kbdAddEvent = on_kbd;

    static char *passwds[2];
    if (pass && pass[0]) {
        passwds[0] = (char *)pass;
        passwds[1] = NULL;
        g_screen->authPasswdData = (void *)passwds;
        g_screen->passwordCheck = rfbCheckPasswordByList;
        logmsg("rkvnc: 已启用 VNC 密码认证");
    } else {
        logmsg("rkvnc: 未设置密码（无认证，仅限可信局域网）");
    }

    rfbInitServer(g_screen);

    pthread_t tid;
    pthread_create(&tid, NULL, cap_thread, NULL);

    rfbRunEventLoop(g_screen, -1, FALSE);

    g_run = 0;
    return 0;
}
