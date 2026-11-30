/*
 * RK3576 fork 新增：remote-agent 信令服务（WP3）。
 *
 * 协议见 PLAN05 §3.2，JSON 行协议：
 *   C: {"t":"hello","v":1,"dev":"<app-id>","nonce":"<hex>"}
 *   S: {"t":"challenge","nonce":"<hex>","dev":"RK3576-<sn>"}
 *   C: {"t":"auth","proof":"HEX(HMAC-SHA256(token, nonce_c||nonce_s))"}
 *   S: {"t":"auth_ok","caps":{...}}
 *   C: {"t":"start","display":"1280x720","bitrate":4000000,"fps":30}
 *   S: {"t":"ready","video_port":18788,"control_port":18789,"session":"<id>"}
 *
 * 鉴权失败 3 次锁定 60s；hello 后 5s 未 auth 断开。
 * 会话期间保持信令连接：ping→pong，stop 或对端断开时关闭已登记的数据 socket。
 */
package com.rk.remote;

import android.os.Build;
import android.os.SystemProperties;
import android.os.SystemProperties;
import android.util.Log;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.Closeable;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.List;

import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

public final class SignalingServer implements Closeable {

    private static final String TAG = "rkremote-signal";
    private static final int PROTO_VERSION = 1;
    private static final int MAX_FAILURES = 3;
    private static final long LOCK_MS = 60_000L;
    private static final int AUTH_TIMEOUT_MS = 5_000;
    private static final int MAX_LINE = 8 * 1024;

    private final ServerSocket server;
    private final String token;
    private final SecureRandom random = new SecureRandom();
    private final List<Socket> sessionSockets = new ArrayList<>();

    private Socket socket;
    private BufferedReader in;
    private BufferedWriter out;
    private int failures;
    private long lockUntil;

    public SignalingServer(int port, String token) throws IOException {
        this.token = token;
        server = new ServerSocket();
        server.setReuseAddress(true);
        server.bind(new InetSocketAddress(port));
        Log.i(TAG, "信令监听 " + port);
    }

    /** 等一个客户端完成 hello/challenge/auth/start，返回会话参数。 */
    public StartRequest awaitStart() throws IOException, JSONException {
        socket = server.accept();
        socket.setTcpNoDelay(true);
        in = new BufferedReader(new InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8));
        out = new BufferedWriter(new OutputStreamWriter(socket.getOutputStream(), StandardCharsets.UTF_8));

        // 先建立读写流再判锁定，确保锁定期间客户端能收到明确错误而不是读超时
        if (System.currentTimeMillis() < lockUntil) {
            sendError("locked");
            throw new IOException("鉴权失败次数过多，锁定中");
        }

        // hello → challenge
        socket.setSoTimeout(AUTH_TIMEOUT_MS);
        JSONObject hello = readMessage();
        if (hello == null || !"hello".equals(hello.optString("t"))) {
            throw new IOException("首包不是 hello");
        }
        if (hello.optInt("v", 0) != PROTO_VERSION) {
            sendError("bad_version");
            throw new IOException("协议版本不支持: " + hello.optInt("v", 0));
        }
        String clientNonce = hello.optString("nonce", "");
        String serverNonce = randomHex(16);

        JSONObject challenge = new JSONObject();
        challenge.put("t", "challenge");
        challenge.put("nonce", serverNonce);
        challenge.put("dev", deviceName());
        writeMessage(challenge);

        // auth
        socket.setSoTimeout(AUTH_TIMEOUT_MS);
        JSONObject auth = readMessage();
        if (auth == null || !"auth".equals(auth.optString("t"))) {
            throw new IOException("未收到 auth");
        }
        String expected = hmacHex(clientNonce + serverNonce);
        String proof = auth.optString("proof", "");
        if (!MessageDigest.isEqual(expected.getBytes(StandardCharsets.UTF_8),
                proof.toLowerCase().getBytes(StandardCharsets.UTF_8))) {
            failures++;
            if (failures >= MAX_FAILURES) {
                lockUntil = System.currentTimeMillis() + LOCK_MS;
                failures = 0;
                sendError("locked");
            } else {
                sendError("auth_failed");
            }
            throw new IOException("鉴权失败");
        }
        failures = 0;

        JSONObject ok = new JSONObject();
        ok.put("t", "auth_ok");
        JSONObject caps = new JSONObject();
        caps.put("codec", "h264");
        caps.put("max", "1920x1080@60");
        caps.put("display", "1280x720");
        ok.put("caps", caps);
        writeMessage(ok);

        // start
        socket.setSoTimeout(AUTH_TIMEOUT_MS);
        JSONObject start = readMessage();
        if (start == null || !"start".equals(start.optString("t"))) {
            throw new IOException("未收到 start");
        }
        int[] size = parseDisplay(start.optString("display", "1280x720"));
        int dpi = clamp(start.optInt("dpi", 213), 72, 640);
        int bitrate = clamp(start.optInt("bitrate", 4000000), 100_000, 50_000_000);
        int fps = clamp(start.optInt("fps", 30), 1, 120);
        boolean virtual = start.optBoolean("virtual", false);
        String startApp = start.optString("app",
                SystemProperties.get("persist.remote.start_app", "com.android.launcher3"));
        if (startApp.isEmpty()) {
            startApp = "com.android.launcher3";
        }
        String sessionId = randomHex(8);

        socket.setSoTimeout(0);
        Log.i(TAG, "鉴权通过 device=" + hello.optString("dev") + " session=" + sessionId
                + (virtual ? " virtual" : ""));
        return new StartRequest(size[0], size[1], dpi, bitrate, fps, sessionId, virtual, startApp);
    }

    public void sendReady(int videoPort, int controlPort, String sessionId, int width, int height,
            String mode, String startApp) throws IOException, JSONException {
        JSONObject ready = new JSONObject();
        ready.put("t", "ready");
        ready.put("video_port", videoPort);
        ready.put("control_port", controlPort);
        ready.put("session", sessionId);
        // 回传实际生效的显示尺寸（parseDisplay 可能已 clamp），客户端据此做渲染与触控映射
        ready.put("width", width);
        ready.put("height", height);
        // mirror：镜像主屏；virtual：虚拟屏，客户端需发送 START_APP 启动应用才有画面
        ready.put("mode", mode);
        ready.put("start_app", startApp == null ? "" : startApp);
        writeMessage(ready);
    }

    public void sendError(String reason) {
        try {
            JSONObject err = new JSONObject();
            err.put("t", "error");
            err.put("reason", reason);
            writeMessage(err);
        } catch (Exception e) {
            Log.w(TAG, "发送 error 失败", e);
        }
    }

    /** 会话建立后登记数据 socket，收到 stop/断开时统一关闭。 */
    public void attach(Socket... sockets) {
        synchronized (sessionSockets) {
            for (Socket s : sockets) {
                if (s != null) {
                    sessionSockets.add(s);
                }
            }
        }
    }

    /** 会话期间保持信令连接：处理 ping/pong，stop 或对端断开时关闭数据 socket。 */
    public void startWatcher() {
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    String line;
                    while ((line = in.readLine()) != null) {
                        if (line.length() > MAX_LINE) {
                            break;
                        }
                        JSONObject msg = new JSONObject(line);
                        String type = msg.optString("t");
                        if ("ping".equals(type)) {
                            JSONObject pong = new JSONObject();
                            pong.put("t", "pong");
                            pong.put("ts", msg.optLong("ts", 0L));
                            writeMessage(pong);
                        } else if ("stats".equals(type)) {
                            JSONObject stats = new JSONObject();
                            stats.put("t", "stats_ack");
                            writeMessage(stats);
                        } else if ("stop".equals(type)) {
                            Log.i(TAG, "客户端请求 stop");
                            break;
                        }
                    }
                } catch (Exception e) {
                    Log.i(TAG, "信令连接结束: " + e.getMessage());
                } finally {
                    closeSessionSockets();
                }
            }
        }, "rkremote-signal-watch");
        t.setDaemon(true);
        t.start();
    }

    private void closeSessionSockets() {
        synchronized (sessionSockets) {
            for (Socket s : sessionSockets) {
                try {
                    s.close();
                } catch (IOException ignored) {
                    // 已关闭
                }
            }
            sessionSockets.clear();
        }
    }

    private JSONObject readMessage() throws IOException, JSONException {
        String line = in.readLine();
        if (line == null) {
            return null;
        }
        if (line.length() > MAX_LINE) {
            throw new IOException("信令行过长");
        }
        return new JSONObject(line);
    }

    private void writeMessage(JSONObject msg) throws IOException {
        out.write(msg.toString());
        out.write('\n');
        out.flush();
    }

    private String hmacHex(String data) throws IOException {
        try {
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(token.getBytes(StandardCharsets.UTF_8), "HmacSHA256"));
            return toHex(mac.doFinal(data.getBytes(StandardCharsets.UTF_8)));
        } catch (Exception e) {
            throw new IOException("HMAC 计算失败", e);
        }
    }

    private String randomHex(int bytes) {
        byte[] buf = new byte[bytes];
        random.nextBytes(buf);
        return toHex(buf);
    }

    private static String toHex(byte[] data) {
        StringBuilder sb = new StringBuilder(data.length * 2);
        for (byte b : data) {
            sb.append(Character.forDigit((b >> 4) & 0xf, 16));
            sb.append(Character.forDigit(b & 0xf, 16));
        }
        return sb.toString();
    }

    private static int[] parseDisplay(String spec) {
        int w = 1280;
        int h = 720;
        int i = spec.indexOf('x');
        if (i > 0) {
            try {
                w = clamp(Integer.parseInt(spec.substring(0, i).trim()), 320, 4096);
                h = clamp(Integer.parseInt(spec.substring(i + 1).trim()), 240, 4096);
            } catch (NumberFormatException ignored) {
                // 用默认值
            }
        }
        return new int[]{w, h};
    }

    private static int clamp(int v, int min, int max) {
        return v < min ? min : (v > max ? max : v);
    }

    private static String deviceName() {
        String sn = SystemProperties.get("ro.serialno", "");
        if (sn == null || sn.isEmpty()) {
            sn = Build.SERIAL == null ? "unknown" : Build.SERIAL;
        }
        return "RK3576-" + sn;
    }

    /** 本次握手失败后丢弃当前连接，服务继续接受下一个客户端。 */
    public void reset() {
        try {
            if (socket != null) {
                socket.close();
            }
        } catch (IOException ignored) {
            // 已关闭
        }
        socket = null;
        in = null;
        out = null;
    }

    @Override
    public void close() {
        try {
            server.close();
        } catch (IOException ignored) {
            // 已关闭
        }
        try {
            if (socket != null) {
                socket.close();
            }
        } catch (IOException ignored) {
            // 已关闭
        }
    }
}
