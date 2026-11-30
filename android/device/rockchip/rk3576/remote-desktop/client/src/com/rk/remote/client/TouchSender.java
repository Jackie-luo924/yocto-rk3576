/*
 * 控制通道发送器：把触控/按键事件按 scrcpy 控制协议写入控制 socket。
 */
package com.rk.remote.client;

import java.io.Closeable;
import java.io.IOException;
import java.io.OutputStream;
import java.net.Socket;

public final class TouchSender implements Closeable {

    private final Socket socket;
    private final OutputStream out;

    public TouchSender(Socket socket) throws IOException {
        this.socket = socket;
        socket.setTcpNoDelay(true);
        this.out = socket.getOutputStream();
    }

    public synchronized void sendTouch(int action, long pointerId, int x, int y,
            int screenWidth, int screenHeight, float pressure) throws IOException {
        byte[] msg = Proto.touchEvent(action, pointerId, x, y, screenWidth, screenHeight,
                pressure, 0);
        out.write(msg);
        out.flush();
    }

    /** 在服务端当前显示上启动应用（虚拟屏回退时用于产生画面）。 */
    public synchronized void sendStartApp(String packageName) throws IOException {
        out.write(Proto.startApp(packageName));
        out.flush();
    }

    /** 注入按键（音量键等），action 取 KeyEvent.ACTION_DOWN/UP。 */
    public synchronized void sendKey(int action, int keyCode, int repeat, int metaState)
            throws IOException {
        out.write(Proto.keyEvent(action, keyCode, repeat, metaState));
        out.flush();
    }

    @Override
    public void close() {
        try {
            socket.close();
        } catch (IOException ignored) {
            // 已关闭
        }
    }
}
