/*
 * RK3576 fork 新增：remote-agent 入口。
 *
 * 与 scrcpy 上游 Server.main 的区别：
 *   1. 不依赖 adb：先用自研信令（18787）完成鉴权与会话协商，再监听视频/控制 TCP；
 *   2. 常驻进程模型下用 init service 拉起，参数来自 persist.remote.* + 客户端 start 请求；
 *   3. 保持 root（不 drop 到 uid 2000），便于后续 UHID 注入。
 *
 * 一次进程只服务一个客户端，会话结束后退出，由 init 自动重启（非 oneshot）。
 */
package com.rk.remote;

import android.os.SystemProperties;
import android.util.Log;

import com.genymobile.scrcpy.Options;
import com.genymobile.scrcpy.Server;
import com.genymobile.scrcpy.device.SessionConnection;
import com.genymobile.scrcpy.device.TcpConnection;
import com.genymobile.scrcpy.display.DisplayInfo;
import com.genymobile.scrcpy.model.Size;
import com.genymobile.scrcpy.video.VideoConstraints;
import com.genymobile.scrcpy.wrappers.ServiceManager;

import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

public final class AgentMain {

    private static final String TAG = "rkremote";
    private static final String SRC_VERSION = "5.0.1";
    /** 与 scrcpy 的 min_size_alignment 保持一致，保证 ready 尺寸与实际编码尺寸相同。 */
    private static final int SIZE_ALIGNMENT = 16;

    private AgentMain() {
    }

    public static void main(String[] args) {
        try {
            run();
        } catch (Throwable t) {
            Log.e(TAG, "agent 异常退出", t);
            System.exit(1);
        }
    }

    private static void run() throws Exception {
        // 不能直接 return：init 服务非 oneshot，进程退出会被重新拉起，形成重启循环
        boolean logged = false;
        while (!"1".equals(prop("persist.remote.enabled", "1"))) {
            if (!logged) {
                Log.i(TAG, "persist.remote.enabled=0，等待启用");
                logged = true;
            }
            Thread.sleep(5000);
        }

        int signalPort = intProp("persist.remote.signal_port", 18787);
        int videoPort = intProp("persist.remote.video_port", 18788);
        int controlPort = intProp("persist.remote.control_port", 18789);
        // >=0：镜像该显示（默认 0 = 主屏，画面常驻）；-1：新建虚拟屏
        int displayId = intProp("persist.remote.display_id", 0);
        String token = prop("persist.remote.token", "rk3576");
        String logLevel = prop("persist.remote.log_level", "INFO");

        try (SignalingServer signaling = new SignalingServer(signalPort, token)) {
            StartRequest request;
            long lastErrorLogAt = 0;
            while (true) {
                try {
                    request = signaling.awaitStart();
                    break;
                } catch (Exception e) {
                    // 失败（含鉴权锁定）后 2s 再试，日志限频，避免空转刷屏
                    long now = System.currentTimeMillis();
                    if (now - lastErrorLogAt >= 10_000) {
                        Log.w(TAG, "握手失败: " + e.getMessage());
                        lastErrorLogAt = now;
                    }
                    signaling.reset();
                    Thread.sleep(2000);
                }
            }

            // 客户端可强制虚拟屏（镜像受限时的自动回退）
            int effectiveDisplayId = request.virtual ? -1 : displayId;
            String[] scrcpyArgs = buildScrcpyArgs(request, logLevel, effectiveDisplayId);
            Options options = Options.parse(scrcpyArgs);
            int[] actualSize = resolveVideoSize(effectiveDisplayId, request);
            String mode = effectiveDisplayId >= 0 ? "mirror" : "virtual";
            String startApp = "virtual".equals(mode) ? request.startApp : "";

            Log.i(TAG, "会话 " + request.sessionId + " mode=" + mode + " display="
                    + actualSize[0] + "x" + actualSize[1]
                    + " bitrate=" + request.bitrate + " fps=" + request.maxFps
                    + " video=" + videoPort + " control=" + controlPort);

            try (ServerSocket videoServer = newServer(videoPort);
                    ServerSocket controlServer = newServer(controlPort)) {
                // 先监听再告知客户端，避免客户端收到 ready 后立刻连接却拒绝
                signaling.sendReady(videoPort, controlPort, request.sessionId,
                        actualSize[0], actualSize[1], mode, startApp);
                signaling.startWatcher();

                Socket[] pair = acceptPair(videoServer, controlServer);
                signaling.attach(pair);
                Log.i(TAG, "客户端已连接，开始会话");

                SessionConnection connection = new TcpConnection(pair[0], pair[1]);
                Server.prepareMainLooper();
                Server.runSession(options, connection);
            }
        }

        Log.i(TAG, "会话结束，进程退出（由 init 重启）");
        System.exit(0);
    }

    private static String[] buildScrcpyArgs(StartRequest request, String logLevel, int displayId) {
        List<String> args = new ArrayList<>();
        args.add(SRC_VERSION);
        args.add("log_level=" + logLevel);
        args.add("video=true");
        args.add("audio=false");
        args.add("control=true");
        args.add("video_codec=h264");
        if (displayId >= 0) {
            // 镜像模式：直接采集已有点亮的显示（默认主屏），画面常驻，不存在空屏无帧的问题
            args.add("display_id=" + displayId);
        } else {
            // 虚拟屏模式：新建空显示，必须先拉起应用才能出帧
            args.add("new_display=" + request.displaySpec() + "/" + request.dpi);
            args.add("vd_system_decorations=false");
        }
        args.add("max_size=" + Math.max(request.width, request.height));
        // 强制最小尺寸对齐，与 resolveVideoSize 的计算保持一致（编码器实际对齐值可能只有 2）
        args.add("min_size_alignment=" + SIZE_ALIGNMENT);
        args.add("max_fps=" + request.maxFps);
        args.add("video_bit_rate=" + request.bitrate);
        // 我们的客户端自己解析裸流，不需要设备名/流元信息，但保留帧头便于切包
        args.add("send_device_meta=false");
        args.add("send_stream_meta=false");
        args.add("send_frame_meta=true");
        args.add("clipboard_autosync=false");
        args.add("cleanup=false");
        args.add("power_off_on_close=false");
        args.add("stay_awake=true");
        args.add("downsize_on_error=true");
        return args.toArray(new String[0]);
    }

    /**
     * 计算客户端实际会收到的视频尺寸。
     * <p>镜像模式下屏幕尺寸由设备决定，需按 max_size 等比缩放后告知客户端；
     * 虚拟屏模式下与请求一致。读取失败时回退到请求值。
     */
    private static int[] resolveVideoSize(int displayId, StartRequest request) {
        if (displayId < 0) {
            return new int[]{request.width, request.height};
        }
        try {
            DisplayInfo info = ServiceManager.getDisplayManager().getDisplayInfo(displayId);
            if (info == null) {
                return new int[]{request.width, request.height};
            }
            Size size = info.getSize();
            // 注意：DisplayInfo.getSize() 已按当前旋转返回逻辑尺寸，不能再 rotate
            int maxSize = Math.max(request.width, request.height);
            Size out = size.constrain(new VideoConstraints(maxSize, SIZE_ALIGNMENT, null));
            return new int[]{out.getWidth(), out.getHeight()};
        } catch (Exception e) {
            Log.w(TAG, "读取显示尺寸失败，回退请求值: " + e.getMessage());
            return new int[]{request.width, request.height};
        }
    }

    private static ServerSocket newServer(int port) throws Exception {
        ServerSocket server = new ServerSocket();
        server.setReuseAddress(true);
        server.bind(new InetSocketAddress(port));
        return server;
    }

    /** 视频与控制端口各起一个接受线程，谁先到都行；两个都到才建立会话。 */
    private static Socket[] acceptPair(ServerSocket videoServer, ServerSocket controlServer) throws Exception {
        AtomicReference<Socket> video = new AtomicReference<>();
        AtomicReference<Socket> control = new AtomicReference<>();
        CountDownLatch latch = new CountDownLatch(2);
        AtomicReference<Exception> error = new AtomicReference<>();

        Thread videoThread = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    Socket s = videoServer.accept();
                    s.setTcpNoDelay(true);
                    video.set(s);
                } catch (Exception e) {
                    error.set(e);
                } finally {
                    latch.countDown();
                }
            }
        }, "rkremote-video-accept");

        Thread controlThread = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    Socket s = controlServer.accept();
                    s.setTcpNoDelay(true);
                    control.set(s);
                } catch (Exception e) {
                    error.set(e);
                } finally {
                    latch.countDown();
                }
            }
        }, "rkremote-control-accept");

        videoThread.start();
        controlThread.start();
        latch.await(60, TimeUnit.SECONDS);

        if (error.get() != null) {
            throw error.get();
        }
        Socket v = video.get();
        Socket c = control.get();
        if (v == null || c == null) {
            if (v != null) {
                v.close();
            }
            if (c != null) {
                c.close();
            }
            throw new IllegalStateException("60s 内未等到视频与控制两个连接");
        }
        return new Socket[]{v, c};
    }

    private static String prop(String key, String def) {
        String v = SystemProperties.get(key, def);
        return (v == null || v.isEmpty()) ? def : v;
    }

    private static int intProp(String key, int def) {
        try {
            return Integer.parseInt(prop(key, String.valueOf(def)));
        } catch (NumberFormatException e) {
            return def;
        }
    }
}
