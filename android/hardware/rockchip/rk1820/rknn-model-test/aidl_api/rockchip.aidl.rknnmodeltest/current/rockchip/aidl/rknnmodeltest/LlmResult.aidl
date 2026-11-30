package rockchip.aidl.rknnmodeltest;

@VintfStability
parcelable LlmResult {
    float ttftMs;
    float tpot;
    float prefillPerSecond;
    float tps;
    float totalTime;
    int totalRuns;
    float loadModelCost;
    float modelMemory;
    String modelName;
    String deviceId;
}
