/*
 * H.264 硬解 + 直出 Surface（零缓冲，丢帧优于延迟累积）。
 */
package com.rk.remote.client;

import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Build;
import android.util.Log;
import android.view.Surface;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

public final class H264Decoder {

    private static final String TAG = "rkremote-decode";
    private static final int QUEUE_CAPACITY = 30;
    /** config / 关键帧在输入缓冲暂不可用时允许的重试次数。 */
    private static final int MAX_RETRY = 2;

    public interface Listener {
        void onFrame(long ptsUs);
    }

    private static final class Frame {
        final byte[] data;
        final long ptsUs;
        final boolean config;
        final boolean keyFrame;

        Frame(byte[] data, long ptsUs, boolean config, boolean keyFrame) {
            this.data = data;
            this.ptsUs = ptsUs;
            this.config = config;
            this.keyFrame = keyFrame;
        }
    }

    private final Surface surface;
    private final int width;
    private final int height;
    private final Listener listener;
    private final ArrayBlockingQueue<Frame> queue = new ArrayBlockingQueue<>(QUEUE_CAPACITY);
    private final MediaCodec.BufferInfo bufferInfo = new MediaCodec.BufferInfo();
    private final AtomicInteger droppedFrames = new AtomicInteger();

    private volatile MediaCodec codec;
    private Thread thread;
    private volatile boolean running;

    public H264Decoder(Surface surface, int width, int height, Listener listener) {
        this.surface = surface;
        this.width = width;
        this.height = height;
        this.listener = listener;
    }

    public int getWidth() {
        return width;
    }

    public int getHeight() {
        return height;
    }

    /** 队列满时丢弃的帧数（不含主动清空），用于 CP3 卡顿定位。 */
    public int getDroppedFrames() {
        return droppedFrames.get();
    }

    public void start() throws IOException {        MediaFormat format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            format.setInteger(MediaFormat.KEY_LOW_LATENCY, 1);
        }
        MediaCodec c = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
        c.configure(format, surface, null, 0);
        c.start();
        codec = c;
        running = true;

        thread = new Thread(new Runnable() {
            @Override
            public void run() {
                loop();
            }
        }, "rkremote-decode");
        thread.start();
    }

    private void loop() {
        Frame pending = null;
        int retries = 0;
        while (running) {
            MediaCodec c = codec;
            if (c == null) {
                running = false;
                return;
            }
            try {
                Frame frame = pending;
                pending = null;
                if (frame == null) {
                    frame = queue.poll(10, TimeUnit.MILLISECONDS);
                }
                if (frame != null) {
                    if (feed(c, frame)) {
                        retries = 0;
                    } else if ((frame.config || frame.keyFrame) && retries < MAX_RETRY) {
                        // 输入缓冲暂时不可用：config/关键帧保留到下一轮，避免解码器长时间无参数
                        pending = frame;
                        retries++;
                    }
                }
                drainOutput(c);
            } catch (InterruptedException e) {
                return;
            } catch (RuntimeException e) {
                if (running) {
                    Log.w(TAG, "解码循环异常，退出", e);
                }
                running = false;
                return;
            }
        }
    }

    /** @return true 表示该帧已提交或被主动丢弃，false 表示输入缓冲暂不可用、可稍后重试。 */
    private boolean feed(MediaCodec c, Frame frame) {
        int index = c.dequeueInputBuffer(10_000);
        if (index < 0) {
            return false;
        }
        ByteBuffer buffer = c.getInputBuffer(index);
        if (buffer == null) {
            c.queueInputBuffer(index, 0, 0, frame.ptsUs, 0);
            return true;
        }
        if (buffer.capacity() < frame.data.length) {
            // 无法容纳该帧：仍需归还索引，否则输入缓冲永久泄漏
            c.queueInputBuffer(index, 0, 0, frame.ptsUs, 0);
            Log.w(TAG, "输入缓冲不足，丢弃 " + frame.data.length + "B 帧");
            return true;
        }
        buffer.clear();
        buffer.put(frame.data);
        int flags = frame.config ? MediaCodec.BUFFER_FLAG_CODEC_CONFIG : 0;
        c.queueInputBuffer(index, 0, frame.data.length, frame.ptsUs, flags);
        return true;
    }

    private void drainOutput(MediaCodec c) {
        while (true) {
            int index = c.dequeueOutputBuffer(bufferInfo, 0);
            if (index >= 0) {
                c.releaseOutputBuffer(index, true);
                Listener l = listener;
                if (l != null) {
                    l.onFrame(bufferInfo.presentationTimeUs);
                }
            } else if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                Log.i(TAG, "输出格式: " + c.getOutputFormat());
            } else {
                return;
            }
        }
    }

    public void queue(byte[] data, long ptsUs, boolean config, boolean keyFrame) {
        if (!running) {
            return;
        }
        Frame frame = new Frame(data, ptsUs, config, keyFrame);
        if (queue.offer(frame)) {
            return;
        }
        if (config) {
            // SPS/PPS 不能丢：清空积压后重新入队
            droppedFrames.addAndGet(queue.size());
            queue.clear();
            queue.offer(frame);
            return;
        }
        Frame dropped = queue.poll();
        if (dropped != null) {
            droppedFrames.incrementAndGet();
            queue.offer(frame);
        }
    }

    public void stop() {
        running = false;
        Thread t = thread;
        thread = null;
        if (t != null) {
            t.interrupt();
            try {
                // 先等解码线程退出，再停/释放 codec，避免与之并发访问
                t.join(300);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
        MediaCodec c = codec;
        codec = null;
        if (c != null) {
            try {
                c.stop();
            } catch (IllegalStateException ignored) {
                // 未启动或已停止
            }
            c.release();
        }
        queue.clear();
    }
}
