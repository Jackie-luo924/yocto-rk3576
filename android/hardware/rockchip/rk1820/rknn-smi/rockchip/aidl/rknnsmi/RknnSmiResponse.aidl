package rockchip.aidl.rknnsmi;

@VintfStability
parcelable RknnSmiResponse {
    int status;
    byte[] data;
    int dataSize;
    String strData;
    int intValue;
    int task_id;
    int deviceId;
    int chipId;
    rockchip.aidl.rknnsmi.RknnSmiCmd cmd;
}

