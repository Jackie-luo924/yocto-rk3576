package rockchip.aidl.rknnmodeltest;

@VintfStability
parcelable LlmConfig {
    String modelPath;
    String weightPath;
    String tokenizerPath;
    String embeddingPath;
    int coreMask;
    int maxContextLen;
    long nInputTokens;
    int maxNewTokens;
    int cntLoop;
    float timeLoop;
    int deviceId;
}
