/*
 * 触控覆盖层：把屏幕坐标映射到远程虚拟显示坐标（含 letterbox 校正），
 * 按 scrcpy 语义拆分到 pointerId 级别的 DOWN / MOVE / UP。
 */
package com.rk.remote.client;

import android.content.Context;
import android.view.MotionEvent;
import android.view.View;

public final class TouchView extends View {

    public interface Listener {
        void onTouch(int action, long pointerId, float x, float y, float pressure);
    }

    private Listener listener;
    private int displayWidth = 1280;
    private int displayHeight = 720;

    public TouchView(Context context) {
        super(context);
    }

    public void setListener(Listener listener) {
        this.listener = listener;
    }

    public void setDisplaySize(int width, int height) {
        displayWidth = width;
        displayHeight = height;
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (listener == null) {
            return true;
        }
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                int index = event.getActionIndex();
                emit(Proto.ACTION_DOWN, event, index, 1f);
                break;
            }
            case MotionEvent.ACTION_MOVE: {
                for (int i = 0; i < event.getPointerCount(); i++) {
                    emit(Proto.ACTION_MOVE, event, i, 1f);
                }
                break;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                int index = event.getActionIndex();
                emit(Proto.ACTION_UP, event, index, 0f);
                break;
            }
            case MotionEvent.ACTION_CANCEL: {
                for (int i = 0; i < event.getPointerCount(); i++) {
                    emit(Proto.ACTION_UP, event, i, 0f);
                }
                break;
            }
            default:
                break;
        }
        return true;
    }

    private void emit(int action, MotionEvent event, int index, float pressure) {
        float[] point = map(event.getX(index), event.getY(index));
        listener.onTouch(action, event.getPointerId(index), point[0], point[1], pressure);
    }

    /** 视图像素 → 虚拟显示像素；保持宽高比并居中（letterbox）。 */
    private float[] map(float x, float y) {
        float viewW = getWidth();
        float viewH = getHeight();
        if (viewW <= 0 || viewH <= 0) {
            return new float[]{0f, 0f};
        }
        float scale = Math.min(viewW / displayWidth, viewH / displayHeight);
        float offsetX = (viewW - displayWidth * scale) / 2f;
        float offsetY = (viewH - displayHeight * scale) / 2f;
        float dx = (x - offsetX) / scale;
        float dy = (y - offsetY) / scale;
        // 四舍五入而非截断，保证九宫格标定误差 ≤1px
        dx = Math.max(0f, Math.min(displayWidth - 1, dx));
        dy = Math.max(0f, Math.min(displayHeight - 1, dy));
        return new float[]{Math.round(dx), Math.round(dy)};
    }
}
