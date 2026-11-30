package rockchip.aidl.rknnmodeltest;

import android.os.ParcelFileDescriptor;
import rockchip.aidl.rknnmodeltest.CnnConfig;
import rockchip.aidl.rknnmodeltest.LlmConfig;
import rockchip.aidl.rknnmodeltest.VlmConfig;
import rockchip.aidl.rknnmodeltest.IRknnModelTestCallback;

@VintfStability
interface IRknnModelTest {
    void runLlmTest(
            in LlmConfig config,
            in @nullable ParcelFileDescriptor modelFd,
            in @nullable ParcelFileDescriptor weightFd,
            in @nullable ParcelFileDescriptor tokenizerFd,
            in @nullable ParcelFileDescriptor embeddingFd,
            in IRknnModelTestCallback callback);
    void runVlmTest(
            in VlmConfig config,
            in @nullable ParcelFileDescriptor visionModelFd,
            in @nullable ParcelFileDescriptor visionWeightFd,
            in @nullable ParcelFileDescriptor llmModelFd,
            in @nullable ParcelFileDescriptor llmWeightFd,
            in @nullable ParcelFileDescriptor tokenizerFd,
            in @nullable ParcelFileDescriptor embeddingFd,
            in @nullable ParcelFileDescriptor imageFd,
            in @nullable ParcelFileDescriptor promptIniFd,
            in IRknnModelTestCallback callback);
    void runCnnTest(
            in CnnConfig config,
            in @nullable ParcelFileDescriptor modelFd,
            in @nullable ParcelFileDescriptor weightFd,
            in @nullable ParcelFileDescriptor imageFd,
            in IRknnModelTestCallback callback);
}

