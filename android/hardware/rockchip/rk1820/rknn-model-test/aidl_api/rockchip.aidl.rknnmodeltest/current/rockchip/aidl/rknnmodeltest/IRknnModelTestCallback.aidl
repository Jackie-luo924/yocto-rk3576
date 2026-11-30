package rockchip.aidl.rknnmodeltest;

import rockchip.aidl.rknnmodeltest.TestResultData;

@VintfStability
interface IRknnModelTestCallback {
    const int TEST_TYPE_UNKNOWN = 0;
    const int TEST_TYPE_LLM = 1;
    const int TEST_TYPE_VLM = 2;
    const int TEST_TYPE_CNN = 3;

    const int ERROR_CODE_UNKNOWN = 0;
    const int ERROR_CODE_MISSING_PATH = 1;
    const int ERROR_CODE_MODEL_NOT_FOUND = 2;
    const int ERROR_CODE_WEIGHT_NOT_FOUND = 3;
    const int ERROR_CODE_TOKENIZER_NOT_FOUND = 4;
    const int ERROR_CODE_EMBEDDING_NOT_FOUND = 5;
    const int ERROR_CODE_IMAGE_NOT_FOUND = 6;
    const int ERROR_CODE_PROMPT_INI_NOT_FOUND = 7;
    const int ERROR_CODE_INIT_FAILED = 8;
    const int ERROR_CODE_RUN_FAILED = 9;
    const int ERROR_CODE_GET_RESULT_FAILED = 10;

    const int PROGRESS_CODE_UNKNOWN = 0;
    const int PROGRESS_CODE_START = 1;
    const int PROGRESS_CODE_LOADING_MODEL = 2;
    const int PROGRESS_CODE_RUNNING = 3;
    const int PROGRESS_CODE_COMPLETE = 4;

    void onProgress(in int testType, in int progressCode);
    void onTestComplete(in int testType, in int errorCode, in TestResultData result, in String info);
}
