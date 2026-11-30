/*
 * RK3576 fork 新增：基于 TCP 的会话连接实现。
 *
 * scrcpy 上游用 LocalSocket 与 adb 隧道通信；本固件不依赖 adb，
 * 因此把视频流与控制流改成两个 TCP 端口：
 *   - video  ：H.264 裸流（每帧带 12 字节包头）
 *   - control：scrcpy 控制消息（触控/键鼠注入）
 */
package com.genymobile.scrcpy.device;

import com.genymobile.scrcpy.control.ControlChannel;
import com.genymobile.scrcpy.util.IO;
import com.genymobile.scrcpy.util.StringUtils;

import android.os.ParcelFileDescriptor;

import java.io.FileDescriptor;
import java.io.IOException;
import java.net.Socket;
import java.nio.charset.StandardCharsets;

public final class TcpConnection implements SessionConnection {

    private static final int DEVICE_NAME_FIELD_LENGTH = 64;

    private final Socket videoSocket;
    private final Socket controlSocket;
    // ParcelFileDescriptor 包装的是 socket 的同一个 fd，必须保留引用；
    // close 该 PFD 即关闭底层 socket fd，因此关闭顺序为 PFD → socket
    private final ParcelFileDescriptor videoPfd;
    private final FileDescriptor videoFd;
    private final ControlChannel controlChannel;

    public TcpConnection(Socket videoSocket, Socket controlSocket) throws IOException {
        this.videoSocket = videoSocket;
        this.controlSocket = controlSocket;
        this.videoPfd = videoSocket != null ? ParcelFileDescriptor.fromSocket(videoSocket) : null;
        this.videoFd = videoPfd != null ? videoPfd.getFileDescriptor() : null;
        this.controlChannel = controlSocket != null ? new ControlChannel(controlSocket) : null;
    }

    @Override
    public FileDescriptor getVideoFd() {
        return videoFd;
    }

    @Override
    public FileDescriptor getAudioFd() {
        // WP1 不开音频通道
        return null;
    }

    @Override
    public ControlChannel getControlChannel() {
        return controlChannel;
    }

    @Override
    public void sendDeviceMeta(String deviceName) throws IOException {
        if (videoFd == null) {
            return;
        }
        byte[] buffer = new byte[DEVICE_NAME_FIELD_LENGTH];
        byte[] deviceNameBytes = deviceName.getBytes(StandardCharsets.UTF_8);
        int len = StringUtils.getUtf8TruncationIndex(deviceNameBytes, DEVICE_NAME_FIELD_LENGTH - 1);
        System.arraycopy(deviceNameBytes, 0, buffer, 0, len);
        IO.writeFully(videoFd, buffer, 0, buffer.length);
    }

    @Override
    public void shutdown() {
        try {
            if (videoSocket != null) {
                videoSocket.shutdownOutput();
            }
        } catch (IOException e) {
            // 连接可能已断开，忽略
        }
        try {
            if (controlSocket != null) {
                controlSocket.shutdownOutput();
            }
        } catch (IOException e) {
            // 同上
        }
    }

    @Override
    public void close() {
        if (videoPfd != null) {
            try {
                videoPfd.close();
            } catch (IOException e) {
                // ignore
            }
        }
        closeQuietly(videoSocket);
        closeQuietly(controlSocket);
    }

    private static void closeQuietly(Socket socket) {
        if (socket != null) {
            try {
                socket.close();
            } catch (IOException e) {
                // ignore
            }
        }
    }
}
