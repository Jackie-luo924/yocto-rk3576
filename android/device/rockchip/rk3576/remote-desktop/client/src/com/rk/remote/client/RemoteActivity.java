/*
 * 会话页：信令握手 → 连接视频/控制 → 硬解渲染 → 触控回传。
 *
 * 状态机（ARCH01 §5）：
 *   IDLE → CONNECTING → STREAMING
 *                    ↘ FALLBACK（镜像无首帧）→ STREAMING
 *   STREAMING → RECONNECTING（断流，退避 1/2/3s）→ STREAMING
 *   任意 → ERROR（鉴权失败 / 重连耗尽），点击覆盖层重试。
 *
 * 统计（fps / 码率 / 首帧 / 丢弃帧）直接叠在画面上，便于 CP2 现场取证。
 */
package com.rk.remote.client;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.SocketException;
import java.net.SocketTimeoutException;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;

public final class RemoteActivity extends Activity implements SurfaceHolder.Callback {

    private static final String TAG = "rkremote-client";

    static final String EXTRA_HOST = "host";
    static final String EXTRA_TOKEN = "token";
    static final String EXTRA_DISPLAY = "display";
    static final String EXTRA_BITRATE = "bitrate";
    static final String EXTRA_FPS = "fps";
    static final String EXTRA_VIRTUAL = "virtual";
    static final String EXTRA_VOLUME_KEYS = "volume_keys";

    private static final int DEFAULT_BITRATE = 4_000_000;
    private static final int DEFAULT_FPS = 30;
    private static final int MIN_BITRATE = 100_000;
    private static final int MAX_BITRATE = 50_000_000;
    private static final int MAX_FPS = 120;
    private static final int MAX_FRAME_SIZE = 32 * 1024 * 1024;

    /** 镜像首帧等待上限：超时视为镜像受限，回退虚拟屏。 */
    private static final int FIRST_FRAME_TIMEOUT_MIRROR_MS = 4_000;
    /** 虚拟屏单次首帧读超时；超时后重发 START_APP。 */
    private static final int FIRST_FRAME_TIMEOUT_VIRTUAL_MS = 2_000;
    /** 首帧后断流判据：编码器每 100ms 重复上一帧，8s 无帧即视为断流。 */
    private static final int STREAM_STALL_TIMEOUT_MS = 8_000;
    /** START_APP 重发次数（覆盖“应用早于虚拟屏创建”的时序）。 */
    private static final int START_APP_MAX_RESENDS = 3;
    /** 首帧后断流的最大重连次数，退避 1s/2s/3s。 */
    private static final int MAX_RECONNECT_ATTEMPTS = 3;
    /** 信令端口暂不可用（agent 正在重启）时的重试：7 次 × 1s。 */
    private static final int SIGNAL_RETRY_COUNT = 7;
    private static final int SIGNAL_RETRY_INTERVAL_MS = 1_000;

    private enum State {
        IDLE, CONNECTING, FALLBACK, STREAMING, RECONNECTING, ERROR
    }

    private SurfaceView surfaceView;
    private AspectFrame aspectFrame;
    private TouchView touchView;
    private TextView statsView;
    private TextView errorView;
    // 每个会话新建：surface 生命周期在前后台切换时会重走一遍
    private volatile CountDownLatch surfaceReady = new CountDownLatch(1);
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService touchExecutor = Executors.newSingleThreadExecutor();

    private volatile State state = State.IDLE;
    private volatile boolean running;
    private volatile Thread sessionThread;
    private volatile H264Decoder decoder;
    private volatile Surface surface;
    private volatile TouchSender touchSender;
    private volatile SignalingClient signaling;
    private volatile Socket videoSocket;

    private final H264Decoder.Listener frameListener = new H264Decoder.Listener() {
        @Override
        public void onFrame(long ptsUs) {
            // 首帧时延以“真正解出并显示”为准，而非网络到达
            if (firstFrameAt == 0) {
                firstFrameAt = SystemClock.elapsedRealtime();
            }
        }
    };

    private String host;
    private String token;
    private int bitrate = DEFAULT_BITRATE;
    private int fps = DEFAULT_FPS;
    /** true：跳过镜像，直接使用虚拟屏（部分机型镜像被系统限制时可手动选择）。 */
    private boolean forceVirtual;
    /** true：音量键转发到远端（调节 EAVB 输出电平）；false：调手机本地音量。 */
    private boolean remoteVolumeKeys = true;
    // 客户端请求的尺寸（重进会话时仍用原始请求，不被实际尺寸覆盖）
    private int requestWidth = 1280;
    private int requestHeight = 720;
    // 服务端 ready 回传的实际尺寸可能被 clamp，会话建立后会被覆盖
    private volatile int displayWidth = 1280;
    private volatile int displayHeight = 720;

    // 以下为“本次尝试”的统计，每次连接/回退/重连前重置
    private volatile long attemptStartedAt;
    private volatile long firstFrameAt;
    private volatile String streamMode = "mirror";
    private int frames;
    private long bytes;
    private int lastFrames;
    private long lastBytes;
    private long lastStatsAt;
    private int reconnectAttempts;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        Intent intent = getIntent();
        host = intent.getStringExtra(EXTRA_HOST);
        token = intent.getStringExtra(EXTRA_TOKEN);
        bitrate = clamp(intent.getIntExtra(EXTRA_BITRATE, DEFAULT_BITRATE), MIN_BITRATE, MAX_BITRATE);
        fps = clamp(intent.getIntExtra(EXTRA_FPS, DEFAULT_FPS), 1, MAX_FPS);
        forceVirtual = intent.getBooleanExtra(EXTRA_VIRTUAL, false);
        remoteVolumeKeys = intent.getBooleanExtra(EXTRA_VOLUME_KEYS, true);
        String spec = intent.getStringExtra(EXTRA_DISPLAY);
        parseDisplay(spec == null ? "1280x720" : spec);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);

        // Surface 按显示宽高比居中（黑边），与 TouchView 的 letterbox 映射保持同一几何
        aspectFrame = new AspectFrame(this, displayWidth, displayHeight);
        surfaceView = new SurfaceView(this);
        aspectFrame.addView(surfaceView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        root.addView(aspectFrame, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        touchView = new TouchView(this);
        touchView.setDisplaySize(displayWidth, displayHeight);
        touchView.setListener(new TouchView.Listener() {
            @Override
            public void onTouch(final int action, final long pointerId, final float x, final float y,
                    final float pressure) {
                final TouchSender sender = touchSender;
                if (sender == null) {
                    return;
                }
                touchExecutor.execute(new Runnable() {
                    @Override
                    public void run() {
                        try {
                            sender.sendTouch(action, pointerId, (int) x, (int) y,
                                    displayWidth, displayHeight, pressure);
                        } catch (IOException e) {
                            Log.w(TAG, "触控发送失败", e);
                        }
                    }
                });
            }
        });
        root.addView(touchView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        statsView = new TextView(this);
        statsView.setTextColor(Color.WHITE);
        statsView.setTextSize(12f);
        statsView.setShadowLayer(2f, 1f, 1f, Color.BLACK);
        statsView.setPadding(dp(12), dp(8), dp(12), dp(8));
        FrameLayout.LayoutParams statsParams = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        statsParams.gravity = Gravity.START | Gravity.BOTTOM;
        root.addView(statsView, statsParams);

        // 错误覆盖层：会话终止后展示原因，点击重试
        errorView = new TextView(this);
        errorView.setTextColor(Color.WHITE);
        errorView.setTextSize(16f);
        errorView.setGravity(Gravity.CENTER);
        errorView.setBackgroundColor(0xCC000000);
        errorView.setPadding(dp(24), dp(24), dp(24), dp(24));
        errorView.setVisibility(View.GONE);
        errorView.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (!running) {
                    errorView.setVisibility(View.GONE);
                    startSession();
                }
            }
        });
        root.addView(errorView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        setContentView(root);
        surfaceView.getHolder().addCallback(this);
        enterImmersiveMode();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (!running) {
            startSession();
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        stopSession();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            enterImmersiveMode();
        }
    }

    /**
     * 音量键转发：连接建立后把音量键注入远端，由系统调整当前媒体流音量，
     * EAVB 输出电平随之变化；未连接或关闭开关时保持手机本地音量行为。
     */
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int keyCode = event.getKeyCode();
        if (remoteVolumeKeys && running && isVolumeKey(keyCode)
                && (event.getAction() == KeyEvent.ACTION_DOWN
                        || event.getAction() == KeyEvent.ACTION_UP)) {
            final TouchSender sender = touchSender;
            if (sender != null) {
                final int action = event.getAction();
                final int repeat = event.getRepeatCount();
                final int metaState = event.getMetaState();
                touchExecutor.execute(new Runnable() {
                    @Override
                    public void run() {
                        try {
                            sender.sendKey(action, keyCode, repeat, metaState);
                        } catch (IOException e) {
                            Log.w(TAG, "音量键发送失败", e);
                        }
                    }
                });
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    private static boolean isVolumeKey(int keyCode) {
        return keyCode == KeyEvent.KEYCODE_VOLUME_UP
                || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE;
    }

    /** 隐藏状态栏/导航栏，滑动可临时呼出（沉浸式粘性）。 */
    @SuppressWarnings("deprecation")
    private void enterImmersiveMode() {
        Window window = getWindow();
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false);
            WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                controller.hide(WindowInsets.Type.systemBars());
                controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            window.getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
    }

    // ---------------------------------------------------------------------
    // 会话状态机
    // ---------------------------------------------------------------------

    private void startSession() {
        running = true;
        hideError();
        reconnectAttempts = 0;
        streamMode = forceVirtual ? "virtual" : "mirror";
        resetAttemptStats();
        surfaceReady = new CountDownLatch(1);
        if (surface != null) {
            // Surface 已存在（surfaceCreated 早于 onResume / 上次暂停未销毁）
            ensureDecoder();
            if (decoder != null) {
                surfaceReady.countDown();
            }
        }
        setState(State.CONNECTING, "连接 " + host + "…");
        sessionThread = new Thread(new Runnable() {
            @Override
            public void run() {
                runSessionLoop();
            }
        }, "rkremote-session");
        sessionThread.start();
    }

    /**
     * 连接主循环：
     *   1) 镜像尝试无首帧 → 虚拟屏回退（仅一次）；
     *   2) 首帧后断流 → 退避重连（最多 3 次）；
     *   3) 鉴权/协议错误 → 终止并展示重试入口。
     */
    private void runSessionLoop() {
        boolean virtual = forceVirtual;
        while (running) {
            try {
                sessionLoop(virtual);
                return; // running=false，正常退出
            } catch (SignalingClient.Error e) {
                if (running) {
                    fail(e.getMessage());
                }
                return;
            } catch (NoFrameException e) {
                if (!running) {
                    return;
                }
                if (!virtual) {
                    // 镜像受限：自动回退虚拟屏
                    Log.w(TAG, "镜像模式无首帧，回退虚拟屏 + 自动启动应用");
                    virtual = true;
                    resetAttemptStats();
                    setState(State.FALLBACK, "镜像受限，切换虚拟屏…");
                    continue;
                }
                if (tryReconnect(e.getMessage())) {
                    continue;
                }
                if (running) {
                    fail(e.getMessage());
                }
                return;
            } catch (Exception e) {
                if (!running) {
                    return;
                }
                if (frames == 0 && !virtual) {
                    // 首帧前的连接/编码失败（例如镜像被系统拒绝）也回退虚拟屏
                    Log.w(TAG, "首帧前失败，回退虚拟屏: " + describe(e));
                    virtual = true;
                    resetAttemptStats();
                    setState(State.FALLBACK, "镜像受限，切换虚拟屏…");
                    continue;
                }
                if (frames > 0 && tryReconnect(describe(e))) {
                    continue;
                }
                if (running) {
                    fail(describe(e));
                }
                return;
            }
        }
    }

    /** 退避重连：1s / 2s / 3s，最多 3 次。返回 false 表示次数用尽或被中断。 */
    private boolean tryReconnect(String reason) {
        if (reconnectAttempts >= MAX_RECONNECT_ATTEMPTS) {
            return false;
        }
        reconnectAttempts++;
        int delaySec = reconnectAttempts;
        Log.w(TAG, "连接中断，第 " + reconnectAttempts + " 次重连: " + reason);
        setState(State.RECONNECTING, "连接中断，" + delaySec + "s 后重连（"
                + reconnectAttempts + "/" + MAX_RECONNECT_ATTEMPTS + "）…");
        if (!sleepInterruptibly(delaySec * 1000L)) {
            return false;
        }
        resetAttemptStats();
        return true;
    }

    /** 一次连接尝试：信令 → 视频/控制 → 读帧直到中断或停止。 */
    private void sessionLoop(boolean virtual) throws IOException {
        try {
            signaling = connectSignaling(virtual);
            final SignalingClient.Session session = signaling.getSession();
            streamMode = session.mode;

            // 以服务端 ready 的实际尺寸为准（镜像模式可能是 800x1280 等），
            // 同步 Surface/触控映射，并在连接视频前重建解码器，避免尺寸不一致
            if (session.width > 0 && session.height > 0
                    && (session.width != displayWidth || session.height != displayHeight)) {
                final int w = session.width;
                final int h = session.height;
                final CountDownLatch applied = new CountDownLatch(1);
                ui.post(new Runnable() {
                    @Override
                    public void run() {
                        applyVideoSize(w, h);
                        applied.countDown();
                    }
                });
                try {
                    applied.await(1, TimeUnit.SECONDS);
                } catch (InterruptedException e) {
                    throw new IOException("已停止");
                }
            }
            setState(State.CONNECTING, "已连接 " + session.device + "，" + session.width + "x"
                    + session.height + "，等待首帧…");

            CountDownLatch ready = surfaceReady;
            try {
                if (!ready.await(3, TimeUnit.SECONDS)) {
                    throw new IOException("Surface 3s 内未就绪");
                }
            } catch (InterruptedException e) {
                throw new IOException("已停止");
            }
            if (!ensureDecoderSync()) {
                throw new IOException("解码器不可用");
            }

            Socket video = connect(host, session.videoPort);
            videoSocket = video;
            Socket control = connect(host, session.controlPort);
            touchSender = new TouchSender(control);

            // 虚拟屏是空显示：拉起应用后才有图层更新，编码器才会出帧
            final boolean virtualMode = "virtual".equals(session.mode);
            if (virtualMode && !session.startApp.isEmpty()) {
                sendStartAppSafe(session.startApp);
            }
            long lastStartAppAt = SystemClock.elapsedRealtime();
            int startAppResends = 0;

            DataInputStream input = new DataInputStream(
                    new BufferedInputStream(video.getInputStream()));
            byte[] header = new byte[Proto.FRAME_HEADER_SIZE];
            // 首帧前设读超时，用于检测“镜像被限制/无画面”
            video.setSoTimeout(virtualMode ? FIRST_FRAME_TIMEOUT_VIRTUAL_MS
                    : FIRST_FRAME_TIMEOUT_MIRROR_MS);
            while (running) {
                Proto.FrameHeader frame;
                byte[] payload;
                try {
                    input.readFully(header);
                    frame = Proto.parseFrameHeader(header);
                    if (frame.size <= 0 || frame.size > MAX_FRAME_SIZE) {
                        throw new IOException("帧长度异常: " + frame.size);
                    }
                    payload = new byte[frame.size];
                    input.readFully(payload);
                } catch (SocketTimeoutException e) {
                    if (frames == 0) {
                        long now = SystemClock.elapsedRealtime();
                        // START_APP 可能早于虚拟屏创建被丢弃，按 2s 间隔重发几次
                        if (virtualMode && startAppResends < START_APP_MAX_RESENDS
                                && now - lastStartAppAt >= FIRST_FRAME_TIMEOUT_VIRTUAL_MS) {
                            startAppResends++;
                            lastStartAppAt = now;
                            sendStartAppSafe(session.startApp);
                            continue;
                        }
                        throw new NoFrameException("首帧超时（" + session.mode + "）");
                    }
                    throw new IOException("视频流中断", e);
                }

                H264Decoder d = decoder;
                if (d != null) {
                    d.queue(payload, frame.ptsUs(), frame.isConfig(), frame.isKeyFrame());
                }
                if (!frame.isConfig()) {
                    frames++;
                    bytes += frame.size;
                    if (frames == 1) {
                        // 首帧后改为断流检测；编码器 100ms 重复帧保证静态画面也有数据
                        reconnectAttempts = 0;
                        video.setSoTimeout(STREAM_STALL_TIMEOUT_MS);
                        setState(State.STREAMING, "");
                    }
                }
                publishStatsIfNeeded();
            }
        } catch (NoFrameException | SignalingClient.Error e) {
            throw e;
        } catch (IOException | RuntimeException e) {
            if (!running) {
                return; // 用户暂停/退出，不当作错误
            }
            if (frames == 0) {
                // 首帧前的失败统一交给状态机决定“回退”还是“报错”
                throw new NoFrameException("连接失败: " + describe(e));
            }
            throw (e instanceof IOException) ? (IOException) e : new IOException(e);
        } finally {
            // 已被新会话接管时不清理，避免关掉新会话的 socket
            if (Thread.currentThread() == sessionThread) {
                closeQuietly(videoSocket);
                videoSocket = null;
                TouchSender sender = touchSender;
                touchSender = null;
                if (sender != null) {
                    sender.close();
                }
                SignalingClient sig = signaling;
                signaling = null;
                if (sig != null) {
                    sig.close();
                }
            }
        }
    }

    private void fail(final String reason) {
        running = false;
        Log.w(TAG, "会话终止: " + reason);
        ui.post(new Runnable() {
            @Override
            public void run() {
                state = State.ERROR;
                errorView.setText("错误: " + reason + "\n\n点此重试");
                errorView.setVisibility(View.VISIBLE);
                updateStats("错误: " + reason);
            }
        });
    }

    private void setState(State next, final String text) {
        state = next;
        if (text == null || text.isEmpty()) {
            return;
        }
        Log.i(TAG, "状态 " + next + ": " + text);
        ui.post(new Runnable() {
            @Override
            public void run() {
                updateStats(text);
            }
        });
    }

    private void stopSession() {
        running = false;
        closeQuietly(videoSocket);
        videoSocket = null;
        if (sessionThread != null) {
            sessionThread.interrupt();
            sessionThread = null;
        }
        TouchSender sender = touchSender;
        touchSender = null;
        if (sender != null) {
            sender.close();
        }
        SignalingClient sig = signaling;
        signaling = null;
        if (sig != null) {
            sig.close();
        }
        H264Decoder d = decoder;
        decoder = null;
        if (d != null) {
            d.stop();
        }
        state = State.IDLE;
    }

    // ---------------------------------------------------------------------
    // 统计
    // ---------------------------------------------------------------------

    private void resetAttemptStats() {
        frames = 0;
        bytes = 0;
        lastFrames = 0;
        lastBytes = 0;
        firstFrameAt = 0;
        attemptStartedAt = SystemClock.elapsedRealtime();
        lastStatsAt = attemptStartedAt;
    }

    private void publishStatsIfNeeded() {
        long now = SystemClock.elapsedRealtime();
        if (now - lastStatsAt < 1000) {
            return;
        }
        final int fpsValue = (int) ((frames - lastFrames) * 1000L / (now - lastStatsAt));
        final long kbps = (bytes - lastBytes) * 8L / (now - lastStatsAt);
        lastFrames = frames;
        lastBytes = bytes;
        lastStatsAt = now;
        final long first = firstFrameAt;
        final long start = attemptStartedAt;
        final long latency = first == 0 ? -1 : first - start;
        H264Decoder d = decoder;
        final int dropped = d == null ? 0 : d.getDroppedFrames();
        final String mode = "virtual".equals(streamMode) ? "虚拟屏" : "镜像";
        ui.post(new Runnable() {
            @Override
            public void run() {
                String text = String.format(Locale.US,
                        "%d x %d %s | %d fps | %d kbps | 首帧 %s ms | 累计 %d 帧 | 丢弃 %d",
                        displayWidth, displayHeight, mode, fpsValue, kbps,
                        latency < 0 ? "--" : String.valueOf(latency), frames, dropped);
                updateStats(text);
            }
        });
    }

    private void updateStats(String text) {
        if (statsView != null) {
            statsView.setText(text);
        }
    }

    private void hideError() {
        if (errorView != null) {
            errorView.setVisibility(View.GONE);
        }
    }

    // ---------------------------------------------------------------------
    // 解码器 / 尺寸 / 视图
    // ---------------------------------------------------------------------

    /** 应用服务端实际视频尺寸：更新渲染比例、触控映射，必要时按新尺寸重建解码器。 */
    private void applyVideoSize(int w, int h) {
        displayWidth = w;
        displayHeight = h;
        if (aspectFrame != null) {
            aspectFrame.setAspect(w, h);
        }
        if (touchView != null) {
            touchView.setDisplaySize(w, h);
        }
        H264Decoder old = decoder;
        if (old != null && (old.getWidth() != w || old.getHeight() != h)) {
            decoder = null;
            old.stop();
            ensureDecoder();
        } else if (old == null) {
            ensureDecoder();
        }
    }

    /** 在 UI 线程补建解码器（Surface 已存在时）。 */
    private void ensureDecoder() {
        if (decoder != null) {
            return;
        }
        Surface s = surface;
        if (s == null) {
            return;
        }
        H264Decoder d = new H264Decoder(s, displayWidth, displayHeight, frameListener);
        try {
            d.start();
            decoder = d;
        } catch (IOException e) {
            Log.e(TAG, "解码器启动失败", e);
            d.stop();
        }
    }

    /** 让 UI 线程确保解码器就绪，最多等 2s（处理“暂停后 Surface 未重建”的场景）。 */
    private boolean ensureDecoderSync() {
        if (decoder != null) {
            return true;
        }
        final CountDownLatch done = new CountDownLatch(1);
        ui.post(new Runnable() {
            @Override
            public void run() {
                ensureDecoder();
                done.countDown();
            }
        });
        try {
            done.await(2, TimeUnit.SECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        return decoder != null;
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        surface = holder.getSurface();
        H264Decoder old = decoder;
        decoder = null;
        if (old != null) {
            old.stop();
        }
        ensureDecoder();
        surfaceReady.countDown();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        // 分辨率由信令协商决定，这里不需要处理
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        surface = null;
        H264Decoder d = decoder;
        decoder = null;
        if (d != null) {
            d.stop();
        }
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        stopSession();
        touchExecutor.shutdownNow();
    }

    /**
     * 只承载 SurfaceView：按显示宽高比等比缩放并居中，保证画面不被拉伸，
     * 与 TouchView 的 letterbox 坐标映射严格一致。
     */
    private static final class AspectFrame extends FrameLayout {

        private int aspectWidth = 1;
        private int aspectHeight = 1;

        AspectFrame(Context context, int aspectWidth, int aspectHeight) {
            super(context);
            setAspect(aspectWidth, aspectHeight);
        }

        void setAspect(int width, int height) {
            if (width > 0 && height > 0) {
                aspectWidth = width;
                aspectHeight = height;
                requestLayout();
            }
        }

        @Override
        protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
            int width = MeasureSpec.getSize(widthMeasureSpec);
            int height = MeasureSpec.getSize(heightMeasureSpec);
            float scale = Math.min((float) width / aspectWidth, (float) height / aspectHeight);
            int childWidth = Math.round(aspectWidth * scale);
            int childHeight = Math.round(aspectHeight * scale);
            int childWidthSpec = MeasureSpec.makeMeasureSpec(childWidth, MeasureSpec.EXACTLY);
            int childHeightSpec = MeasureSpec.makeMeasureSpec(childHeight, MeasureSpec.EXACTLY);
            for (int i = 0; i < getChildCount(); i++) {
                getChildAt(i).measure(childWidthSpec, childHeightSpec);
            }
            setMeasuredDimension(width, height);
        }

        @Override
        protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            int width = right - left;
            int height = bottom - top;
            for (int i = 0; i < getChildCount(); i++) {
                View child = getChildAt(i);
                int childWidth = child.getMeasuredWidth();
                int childHeight = child.getMeasuredHeight();
                int childLeft = (width - childWidth) / 2;
                int childTop = (height - childHeight) / 2;
                child.layout(childLeft, childTop, childLeft + childWidth, childTop + childHeight);
            }
        }
    }

    // ---------------------------------------------------------------------
    // 网络辅助
    // ---------------------------------------------------------------------

    /** 信令连接重试：agent 一次只服务一个会话，退出后由 init 重启，端口可能短暂不可用。 */
    private SignalingClient connectSignaling(boolean virtual) throws IOException {
        IOException last = null;
        for (int i = 0; i < SIGNAL_RETRY_COUNT; i++) {
            if (!running) {
                throw new IOException("已停止");
            }
            try {
                return SignalingClient.connect(host, Proto.DEFAULT_SIGNAL_PORT, token,
                        requestWidth + "x" + requestHeight, bitrate, fps, virtual);
            } catch (SignalingClient.Error e) {
                // 鉴权/协议错误重试无意义
                throw e;
            } catch (SocketException | SocketTimeoutException e) {
                // 仅端口暂不可用（agent 正在重启）时重试
                last = e;
                if (!sleepInterruptibly(SIGNAL_RETRY_INTERVAL_MS)) {
                    throw new IOException("已停止");
                }
            } catch (org.json.JSONException e) {
                throw new SignalingClient.Error("信令响应解析失败: " + e.getMessage());
            }
        }
        throw last != null ? last : new IOException("信令连接失败");
    }

    private boolean sleepInterruptibly(long ms) {
        try {
            Thread.sleep(ms);
            return running;
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        }
    }

    private void sendStartAppSafe(String packageName) {
        TouchSender sender = touchSender;
        if (sender == null) {
            return;
        }
        try {
            sender.sendStartApp(packageName);
            Log.i(TAG, "发送 START_APP: " + packageName);
        } catch (IOException e) {
            Log.w(TAG, "启动应用失败: " + packageName, e);
        }
    }

    private static String describe(Exception e) {
        String message = e.getMessage();
        return (message == null || message.isEmpty()) ? e.getClass().getSimpleName() : message;
    }

    private static final class NoFrameException extends IOException {
        private static final long serialVersionUID = 1L;

        NoFrameException(String message) {
            super(message);
        }
    }

    private static Socket connect(String host, int port) throws IOException {
        Socket socket = new Socket();
        socket.connect(new InetSocketAddress(host, port), 5000);
        socket.setTcpNoDelay(true);
        return socket;
    }

    private void parseDisplay(String spec) {
        int i = spec.indexOf('x');
        try {
            if (i > 0) {
                requestWidth = Integer.parseInt(spec.substring(0, i).trim());
                requestHeight = Integer.parseInt(spec.substring(i + 1).trim());
            }
        } catch (NumberFormatException ignored) {
            requestWidth = 1280;
            requestHeight = 720;
        }
        displayWidth = requestWidth;
        displayHeight = requestHeight;
    }

    private static int clamp(int value, int min, int max) {
        return value < min ? min : (value > max ? max : value);
    }

    private static void closeQuietly(Socket socket) {
        if (socket != null) {
            try {
                socket.close();
            } catch (IOException ignored) {
                // 已关闭
            }
        }
    }

    private int dp(int value) {
        return (int) (value * getResources().getDisplayMetrics().density);
    }
}
