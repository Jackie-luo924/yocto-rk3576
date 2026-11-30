package rockchip.aidl.rknnmodeltest;

import rockchip.aidl.rknnmodeltest.CnnResult;
import rockchip.aidl.rknnmodeltest.LlmResult;
import rockchip.aidl.rknnmodeltest.VlmResult;

@VintfStability
union TestResultData {
    int empty;
    LlmResult llmResult;
    VlmResult vlmResult;
    CnnResult cnnResult;
}
