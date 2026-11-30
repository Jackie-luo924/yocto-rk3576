package rockchip.aidl.rknnmodeltest;

@VintfStability
parcelable CnnConfig {
    String modelPath;
    String weightPath;
    int coreMask;
    int cntLoop;
    float timeLoop;
    int deviceId;
    String imagePath;
    boolean yuvInput;
}
