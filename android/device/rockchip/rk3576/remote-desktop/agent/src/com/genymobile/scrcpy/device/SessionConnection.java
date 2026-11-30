/*
 * RK3576 fork 新增：把 scrcpy 的 DesktopConnection（LocalSocket / adb 隧道）
 * 抽象成接口，使同一套编码/注入逻辑可以跑在自建 TCP 传输上。
 */
package com.genymobile.scrcpy.device;

import com.genymobile.scrcpy.control.ControlChannel;

import java.io.Closeable;
import java.io.FileDescriptor;
import java.io.IOException;

public interface SessionConnection extends Closeable {

    FileDescriptor getVideoFd();

    /** 本固件首选不带音频（WP1 结论），TCP 实现返回 null。 */
    FileDescriptor getAudioFd();

    ControlChannel getControlChannel();

    void sendDeviceMeta(String deviceName) throws IOException;

    void shutdown() throws IOException;

    @Override
    void close() throws IOException;
}
