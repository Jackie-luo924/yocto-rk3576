package rockchip.aidl.rknnsmi;

import rockchip.aidl.rknnsmi.RknnSmiCmd;

@VintfStability
parcelable RknnSmiRequest {
    int deviceId;
    int chipId;
    rockchip.aidl.rknnsmi.RknnSmiCmd cmd;
    byte[] data;
    int dataSize;
    String strParam;
    int intValue;
}
