/*
 * 信令客户端：hello / challenge / auth / start / ready（PLAN05 §3.2）。
 */
package com.rk.remote.client;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.Closeable;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;

import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

public final class SignalingClient implements Closeable {

    /** 鉴权/协议级错误：重试无意义，直接提示用户。 */
    public static final class Error extends IOException {
        private static final long serialVersionUID = 1L;

        public Error(String message) {
            super(message);
        }
    }

    public static final class Session {
        public final int videoPort;
        public final int controlPort;
        public final int width;
        public final int height;
        public final String id;
        public final String device;
        /** "mirror"：镜像主屏；"virtual"：虚拟屏（需启动应用才有画面）。 */
        public final String mode;
        /** 虚拟屏模式下由客户端拉起、以产生画面的应用包名；镜像模式为空。 */
        public final String startApp;

        Session(int videoPort, int controlPort, int width, int height, String id, String device,
                String mode, String startApp) {
            this.videoPort = videoPort;
            this.controlPort = controlPort;
            this.width = width;
            this.height = height;
            this.id = id;
            this.device = device;
            this.mode = mode;
            this.startApp = startApp;
        }
    }

    private final Socket socket;
    private final BufferedReader in;
    private final BufferedWriter out;
    private Session session;
    private volatile boolean running = true;

    private SignalingClient(Socket socket) throws IOException {
        this.socket = socket;
        socket.setTcpNoDelay(true);
        in = new BufferedReader(new InputStreamReader(socket.getInputStream(), StandardCharsets.UTF_8));
        out = new BufferedWriter(new OutputStreamWriter(socket.getOutputStream(), StandardCharsets.UTF_8));
    }

    public Session getSession() {
        return session;
    }

    /** 建立信令连接并完成鉴权与 start 协商，返回可保持长连的客户端。 */
    public static SignalingClient connect(String host, int port, String token,
            String display, int bitrate, int fps, boolean forceVirtual)
            throws IOException, JSONException {
        Socket socket = new Socket();
        try {
            socket.connect(new InetSocketAddress(host, port), 5000);
            socket.setSoTimeout(5000);
            SignalingClient client = new SignalingClient(socket);
            client.session = client.doHandshake(token, display, bitrate, fps, forceVirtual);
            socket.setSoTimeout(0);
            client.startKeepAlive();
            client.startReader();
            return client;
        } catch (IOException | RuntimeException | JSONException e) {
            try {
                socket.close();
            } catch (IOException ignored) {
                // 已关闭
            }
            throw e;
        }
    }

    private Session doHandshake(String token, String display, int bitrate, int fps,
            boolean forceVirtual) throws IOException, JSONException {
        String clientNonce = randomHex(16);
        JSONObject hello = new JSONObject();
        hello.put("t", "hello");
        hello.put("v", 1);
        hello.put("dev", "rk-remote-client");
        hello.put("nonce", clientNonce);
        write(hello);

        JSONObject challenge = read();
        expect(challenge, "challenge");
        String serverNonce = challenge.optString("nonce", "");
        String device = challenge.optString("dev", "");

        JSONObject auth = new JSONObject();
        auth.put("t", "auth");
        auth.put("proof", hmacHex(token, clientNonce + serverNonce));
        write(auth);

        JSONObject resp = read();
        expect(resp, "auth_ok");

        JSONObject start = new JSONObject();
        start.put("t", "start");
        start.put("display", display);
        start.put("dpi", 213);
        start.put("bitrate", bitrate);
        start.put("fps", fps);
        start.put("virtual", forceVirtual);
        write(start);

        JSONObject ready = read();
        expect(ready, "ready");

        int[] size = parseDisplay(display);
        // 服务端返回实际生效尺寸（可能已 clamp）；缺省回退本地请求值
        int width = ready.optInt("width", size[0]);
        int height = ready.optInt("height", size[1]);
        if (width <= 0 || height <= 0) {
            width = size[0];
            height = size[1];
        }
        return new Session(ready.optInt("video_port", Proto.DEFAULT_VIDEO_PORT),
                ready.optInt("control_port", Proto.DEFAULT_CONTROL_PORT),
                width, height, ready.optString("session"), device,
                ready.optString("mode", "mirror"), ready.optString("start_app", ""));
    }

    /** 后台消费服务端下行（pong / 通知），避免接收缓冲堆积。 */
    private void startReader() {
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    while (running && in.readLine() != null) {
                        // 当前版本下行只有 pong，无需处理
                    }
                } catch (IOException ignored) {
                    // 连接关闭
                }
            }
        }, "rkremote-signal-read");
        t.setDaemon(true);
        t.start();
    }

    private void startKeepAlive() {
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
                while (running) {
                    try {
                        Thread.sleep(5000);
                        JSONObject ping = new JSONObject();
                        ping.put("t", "ping");
                        ping.put("ts", System.currentTimeMillis());
                        write(ping);
                    } catch (InterruptedException e) {
                        return;
                    } catch (IOException e) {
                        return;
                    } catch (JSONException e) {
                        return;
                    }
                }
            }
        }, "rkremote-signal-ping");
        t.setDaemon(true);
        t.start();
    }

    private JSONObject read() throws IOException, JSONException {
        String line = in.readLine();
        if (line == null) {
            throw new IOException("信令连接被关闭");
        }
        return new JSONObject(line);
    }

    private synchronized void write(JSONObject msg) throws IOException {
        out.write(msg.toString());
        out.write('\n');
        out.flush();
    }

    /** 校验响应类型；服务端 `error` 转为可读文案（token 错误 / 锁定 / 版本不符）。 */
    private static void expect(JSONObject msg, String type) throws IOException {
        String actual = msg.optString("t");
        if ("error".equals(actual)) {
            throw new Error(describeError(msg.optString("reason")));
        }
        if (!type.equals(actual)) {
            throw new Error("期望 " + type + "，收到 " + actual);
        }
    }

    private static String describeError(String reason) {
        switch (reason) {
            case "auth_failed":
                return "token 错误，请检查后重试";
            case "locked":
                return "鉴权失败次数过多，设备已锁定 60 秒";
            case "bad_version":
                return "协议版本不匹配（设备与控制端需同源固件）";
            default:
                return "设备拒绝连接: " + reason;
        }
    }

    private static String hmacHex(String token, String data) throws IOException {
        try {
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(token.getBytes(StandardCharsets.UTF_8), "HmacSHA256"));
            byte[] out = mac.doFinal(data.getBytes(StandardCharsets.UTF_8));
            StringBuilder sb = new StringBuilder(out.length * 2);
            for (byte b : out) {
                sb.append(Character.forDigit((b >> 4) & 0xf, 16));
                sb.append(Character.forDigit(b & 0xf, 16));
            }
            return sb.toString();
        } catch (Exception e) {
            throw new IOException("HMAC 计算失败", e);
        }
    }

    private static String randomHex(int bytes) {
        byte[] buf = new byte[bytes];
        new SecureRandom().nextBytes(buf);
        StringBuilder sb = new StringBuilder(bytes * 2);
        for (byte b : buf) {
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
                w = Integer.parseInt(spec.substring(0, i).trim());
                h = Integer.parseInt(spec.substring(i + 1).trim());
            } catch (NumberFormatException ignored) {
                // 用默认值
            }
        }
        return new int[]{w, h};
    }

    @Override
    public void close() {
        running = false;
        try {
            JSONObject stop = new JSONObject();
            stop.put("t", "stop");
            write(stop);
        } catch (Exception ignored) {
            // 连接可能已断开
        }
        try {
            socket.close();
        } catch (IOException ignored) {
            // 已关闭
        }
    }
}
