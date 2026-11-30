package rockchip.aidl.rknnmodeltest;

@VintfStability
parcelable VlmResult {
    float visionTime;
    int genTokens;
    float ttftMs;
    float tps;
    float totalTime;
    int totalRuns;
    float loadVisionModelTime;
    float loadLlmModelTime;
    float modelMemory;
    String modelName;
    String deviceId;
}
