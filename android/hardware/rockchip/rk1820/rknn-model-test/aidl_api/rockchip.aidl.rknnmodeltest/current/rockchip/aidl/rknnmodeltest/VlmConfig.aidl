package rockchip.aidl.rknnmodeltest;

@VintfStability
parcelable VlmConfig {
    String visionModelPath;
    String visionWeightPath;
    String llmModelPath;
    String llmWeightPath;
    String tokenizerPath;
    String embeddingPath;
    int visionCoreMask;
    int llmCoreMask;
    String imagePath;
    String promptIniPath;
    int visionLoop;
    int llmLoop;
    float timeLoop;
    int deviceId;
}
