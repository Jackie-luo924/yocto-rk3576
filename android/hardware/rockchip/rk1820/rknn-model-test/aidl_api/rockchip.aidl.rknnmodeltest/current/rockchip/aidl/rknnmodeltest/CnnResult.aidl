package rockchip.aidl.rknnmodeltest;

@VintfStability
parcelable CnnResult {
    float totalTime;
    float avgCost;
    float avgFps;
    float modelMemory;
    int inferCnt;
    String modelName;
    String deviceId;
    String inputFormat;
}
