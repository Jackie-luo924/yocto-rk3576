/*
 * 协议常量与报文构造（与控制端 agent 对齐）。
 *
 * 视频帧：scrcpy 帧格式 [ptsAndFlags(8B BE) | packetSize(4B BE)] + H.264 数据
 * 控制消息：scrcpy 控制协议，多字节字段为大端（DataInputStream）
 */
package com.rk.remote.client;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

public final class Proto {

    public static final String VERSION = "1";
    public static final int DEFAULT_SIGNAL_PORT = 18787;
    public static final int DEFAULT_VIDEO_PORT = 18788;
    public static final int DEFAULT_CONTROL_PORT = 18789;

    public static final long PACKET_FLAG_CONFIG = 1L << 62;
    public static final long PACKET_FLAG_KEY_FRAME = 1L << 61;

    /** 帧头：ptsAndFlags(8B BE) + packetSize(4B BE)，flags 压在 pts 的高位。 */
    public static final int FRAME_HEADER_SIZE = 12;

    /** scrcpy 控制消息类型：注入按键（type=0） */
    private static final int TYPE_INJECT_KEYCODE = 0;
    /** scrcpy 控制消息类型：注入触控 */
    private static final int TYPE_INJECT_TOUCH_EVENT = 2;
    /** scrcpy 控制消息类型：在当前显示启动应用 */
    private static final int TYPE_START_APP = 16;
    /** MotionEvent 动作 */
    public static final int ACTION_DOWN = 0;
    public static final int ACTION_UP = 1;
    public static final int ACTION_MOVE = 2;

    private Proto() {
    }

    public static final class FrameHeader {
        public final long ptsAndFlags;
        public final int size;

        FrameHeader(long ptsAndFlags, int size) {
            this.ptsAndFlags = ptsAndFlags;
            this.size = size;
        }

        public boolean isConfig() {
            return (ptsAndFlags & PACKET_FLAG_CONFIG) != 0;
        }

        public boolean isKeyFrame() {
            return (ptsAndFlags & PACKET_FLAG_KEY_FRAME) != 0;
        }

        public long ptsUs() {
            return ptsAndFlags & ~(PACKET_FLAG_CONFIG | PACKET_FLAG_KEY_FRAME);
        }
    }

    public static FrameHeader parseFrameHeader(byte[] header) {
        // 服务端 Streamer.headerBuffer 为 ByteBuffer 默认序（BIG_ENDIAN），此处必须一致
        ByteBuffer buf = ByteBuffer.wrap(header).order(ByteOrder.BIG_ENDIAN);
        long ptsAndFlags = buf.getLong();
        int size = buf.getInt();
        return new FrameHeader(ptsAndFlags, size);
    }

    /**
     * 构造 START_APP（type=16，文本为 1 字节长度前缀 + UTF-8，与 ControlMessageReader.parseStartApp 对齐）。
     */
    public static byte[] startApp(String packageName) {
        byte[] text = packageName.getBytes(java.nio.charset.StandardCharsets.UTF_8);
        int len = Math.min(text.length, 255);
        ByteBuffer buf = ByteBuffer.allocate(2 + len).order(ByteOrder.BIG_ENDIAN);
        buf.put((byte) TYPE_START_APP);
        buf.put((byte) len);
        buf.put(text, 0, len);
        return buf.array();
    }

    /**
     * 构造 INJECT_KEYCODE（14 字节，大端），与 ControlMessageReader.parseInjectKeycode 对齐。
     * type(1) action(1) keycode(4) repeat(4) metaState(4)
     */
    public static byte[] keyEvent(int action, int keyCode, int repeat, int metaState) {
        ByteBuffer buf = ByteBuffer.allocate(14).order(ByteOrder.BIG_ENDIAN);
        buf.put((byte) TYPE_INJECT_KEYCODE);
        buf.put((byte) action);
        buf.putInt(keyCode);
        buf.putInt(repeat);
        buf.putInt(metaState);
        return buf.array();
    }

    /**
     * 构造 INJECT_TOUCH_EVENT（32 字节，大端）。
     * type(1) action(1) pointerId(8) x(4) y(4) w(2) h(2) pressure(2) actionButton(4) buttons(4)
     */
    public static byte[] touchEvent(int action, long pointerId, int x, int y,
            int screenWidth, int screenHeight, float pressure, int buttons) {
        ByteBuffer buf = ByteBuffer.allocate(32).order(ByteOrder.BIG_ENDIAN);
        buf.put((byte) TYPE_INJECT_TOUCH_EVENT);
        buf.put((byte) action);
        buf.putLong(pointerId);
        buf.putInt(x);
        buf.putInt(y);
        buf.putShort((short) screenWidth);
        buf.putShort((short) screenHeight);
        int p = pressure >= 1f ? 0xffff : (int) (pressure * 0x10000);
        buf.putShort((short) p);
        buf.putInt(0); // actionButton
        buf.putInt(buttons);
        return buf.array();
    }
}
