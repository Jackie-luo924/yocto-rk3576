package com.genymobile.scrcpy.wrappers;

import com.genymobile.scrcpy.util.Ln;

import android.content.res.Configuration;
import android.graphics.Rect;
import android.os.Parcel;
import android.os.RemoteException;
import android.view.IDisplayWindowListener;

import java.util.List;

public class DisplayWindowListener extends IDisplayWindowListener.Stub {
    @Override
    public void onDisplayAdded(int displayId) {
        // empty default implementation
    }

    @Override
    public void onDisplayConfigurationChanged(int displayId, Configuration newConfig) {
        // empty default implementation
    }

    @Override
    public void onDisplayRemoved(int displayId) {
        // empty default implementation
    }

    // RK3576 fork：Android 14（API 34）的 IDisplayWindowListener 含以下回调，
    // 上游 5.x 面向更新的 SDK 未实现，这里补空实现以满足 A14 桩。
    @Override
    public void onFixedRotationStarted(int displayId, int newRotation) {
        // not interested
    }

    @Override
    public void onFixedRotationFinished(int displayId) {
        // not interested
    }

    @Override
    public void onKeepClearAreasChanged(int displayId, List<Rect> restricted, List<Rect> unfocused) {
        // not interested
    }

    @Override
    public boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        try {
            return super.onTransact(code, data, reply, flags);
        } catch (AbstractMethodError e) {
            Ln.v("Ignoring AbstractMethodError: " + e.getMessage());
            // Ignore unknown methods, write default response to reply parcel
            reply.writeNoException();
            return true;
        }
    }
}
