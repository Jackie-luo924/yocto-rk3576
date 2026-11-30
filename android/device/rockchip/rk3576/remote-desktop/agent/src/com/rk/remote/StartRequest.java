/*
 * RK3576 fork 新增：客户端通过信令下发的会话参数。
 */
package com.rk.remote;

public final class StartRequest {

    public final int width;
    public final int height;
    public final int dpi;
    public final int bitrate;
    public final int maxFps;
    public final String sessionId;
    /** 客户端强制使用虚拟屏（镜像被系统限制时由客户端自动回退请求）。 */
    public final boolean virtual;
    /** 虚拟屏模式下需要拉起的应用包名。 */
    public final String startApp;

    public StartRequest(int width, int height, int dpi, int bitrate, int maxFps,
            String sessionId, boolean virtual, String startApp) {
        this.width = width;
        this.height = height;
        this.dpi = dpi;
        this.bitrate = bitrate;
        this.maxFps = maxFps;
        this.sessionId = sessionId;
        this.virtual = virtual;
        this.startApp = startApp;
    }

    public String displaySpec() {
        return width + "x" + height;
    }
}
