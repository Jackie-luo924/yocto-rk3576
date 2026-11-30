/*
 * Copyright 2026 Rockchip Electronics Co. LTD
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */
#include "RknnModelTest.h"
#include <aidl/rockchip/aidl/rknnmodeltest/TestResultData.h>
#include <log/log.h>
#include <vector>
#include <thread>
#include <sstream>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

#include <rknn3_model_test.h>

namespace aidl {
namespace rockchip {
namespace aidl {
namespace rknnmodeltest {
namespace impl {

namespace {

bool isReadableRegularFile(const std::string& path, std::string* errorDetail = nullptr) {
    if (path.empty()) {
        if (errorDetail) {
            *errorDetail = "path is empty";
        }
        return false;
    }

    struct stat st = {};
    if (stat(path.c_str(), &st) != 0) {
        if (errorDetail) {
            int err = errno;
            *errorDetail = "stat failed(errno=" + std::to_string(err) + ", " + strerror(err) + ")";
        }
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        if (errorDetail) {
            *errorDetail = "path is not a regular file";
        }
        return false;
    }

    errno = 0;
    FILE* fp = fopen(path.c_str(), "rb");
    if (fp == nullptr) {
        if (errorDetail) {
            int err = errno;
            *errorDetail = "fopen failed(errno=" + std::to_string(err) + ", " + strerror(err) + ")";
        }
        return false;
    }

    fclose(fp);
    return true;
}

bool hasValidFileDescriptor(const ::ndk::ScopedFileDescriptor& fd) {
    return fd.get() >= 0;
}

::ndk::ScopedFileDescriptor dupFileDescriptor(const ::ndk::ScopedFileDescriptor& fd) {
    if (!hasValidFileDescriptor(fd)) {
        return ::ndk::ScopedFileDescriptor();
    }

    int dupFd = TEMP_FAILURE_RETRY(dup(fd.get()));
    if (dupFd < 0) {
        ALOGE("dup image fd failed: errno=%d, %s", errno, strerror(errno));
        return ::ndk::ScopedFileDescriptor();
    }

    return ::ndk::ScopedFileDescriptor(dupFd);
}

std::string buildProcFdPath(const ::ndk::ScopedFileDescriptor& fd) {
    if (!hasValidFileDescriptor(fd)) {
        return "";
    }
    return "/proc/self/fd/" + std::to_string(fd.get());
}

std::string resolveEffectivePath(const std::string& configuredPath, const ::ndk::ScopedFileDescriptor& fd) {
    return hasValidFileDescriptor(fd) ? buildProcFdPath(fd) : configuredPath;
}

bool duplicateIfNeeded(const char* label,
                       const ::ndk::ScopedFileDescriptor& inputFd,
                       ::ndk::ScopedFileDescriptor* outputFd) {
    if (!outputFd) {
        return false;
    }
    *outputFd = dupFileDescriptor(inputFd);
    if (hasValidFileDescriptor(inputFd) && !hasValidFileDescriptor(*outputFd)) {
        ALOGE("Failed to duplicate %s fd", label);
        return false;
    }
    return true;
}

std::string getDirectoryFromPath(const std::string& path) {
    if (path.empty()) {
        return "";
    }
    std::size_t pos = path.find_last_of('/');
    if (pos == std::string::npos) {
        return "";
    }
    if (pos == 0) {
        return "/";
    }
    return path.substr(0, pos);
}

std::string joinPath(const std::string& dir, const std::string& fileName) {
    if (dir.empty()) {
        return fileName;
    }
    if (dir.back() == '/') {
        return dir + fileName;
    }
    return dir + "/" + fileName;
}

std::string getFileBaseNameWithoutExt(const std::string& path, const std::string& ext) {
    if (path.empty()) {
        return "";
    }
    std::size_t slashPos = path.find_last_of('/');
    std::string name = (slashPos == std::string::npos) ? path : path.substr(slashPos + 1);
    if (!ext.empty() && name.size() > ext.size()) {
        if (name.compare(name.size() - ext.size(), ext.size(), ext) == 0) {
            name.resize(name.size() - ext.size());
        }
    }
    return name;
}

bool isProcFdPath(const std::string& path) {
    static constexpr char kProcFdPrefix[] = "/proc/self/fd/";
    return path.compare(0, sizeof(kProcFdPrefix) - 1, kProcFdPrefix) == 0;
}

std::string selectDisplayModelName(const char* reportedModelName,
                                   const std::string& configuredPath,
                                   const std::string& effectivePath,
                                   const std::string& ext) {
    std::string fallback = getFileBaseNameWithoutExt(configuredPath, ext);
    if (fallback.empty()) {
        fallback = getFileBaseNameWithoutExt(effectivePath, ext);
    }

    if (!reportedModelName || reportedModelName[0] == '\0') {
        return fallback;
    }

    std::string reported(reportedModelName);
    if (isProcFdPath(effectivePath)) {
        std::size_t slashPos = effectivePath.find_last_of('/');
        std::string fdName = (slashPos == std::string::npos) ? effectivePath : effectivePath.substr(slashPos + 1);
        if (reported == fdName) {
            return fallback;
        }
    }

    return reported;
}

constexpr int32_t kTestSuccessCode = 0;

const char* getTestTypeName(int32_t testType) {
    switch (testType) {
        case IRknnModelTestCallback::TEST_TYPE_LLM:
            return "LLM";
        case IRknnModelTestCallback::TEST_TYPE_VLM:
            return "VLM";
        case IRknnModelTestCallback::TEST_TYPE_CNN:
            return "CNN";
        default:
            return "UNKNOWN";
    }
}

const char* getTestSummaryTitle(int32_t testType) {
    switch (testType) {
        case IRknnModelTestCallback::TEST_TYPE_LLM:
            return "RKNN3_LLM_TEST";
        case IRknnModelTestCallback::TEST_TYPE_VLM:
            return "RKNN3_VLM_TEST";
        case IRknnModelTestCallback::TEST_TYPE_CNN:
            return "RKNN3_CNN_TEST";
        default:
            return "RKNN3_UNKNOWN_TEST";
    }
}

const char* getErrorCodeName(int32_t errorCode) {
    switch (errorCode) {
        case IRknnModelTestCallback::ERROR_CODE_MISSING_PATH:
            return "Missing Path";
        case IRknnModelTestCallback::ERROR_CODE_MODEL_NOT_FOUND:
            return "Model Not Found";
        case IRknnModelTestCallback::ERROR_CODE_WEIGHT_NOT_FOUND:
            return "Weight Not Found";
        case IRknnModelTestCallback::ERROR_CODE_TOKENIZER_NOT_FOUND:
            return "Tokenizer Not Found";
        case IRknnModelTestCallback::ERROR_CODE_EMBEDDING_NOT_FOUND:
            return "Embedding Not Found";
        case IRknnModelTestCallback::ERROR_CODE_IMAGE_NOT_FOUND:
            return "Image Not Found";
        case IRknnModelTestCallback::ERROR_CODE_PROMPT_INI_NOT_FOUND:
            return "Prompt Ini Not Found";
        case IRknnModelTestCallback::ERROR_CODE_INIT_FAILED:
            return "Init Failed";
        case IRknnModelTestCallback::ERROR_CODE_RUN_FAILED:
            return "Run Failed";
        case IRknnModelTestCallback::ERROR_CODE_GET_RESULT_FAILED:
            return "Get Result Failed";
        default:
            return "Unknown";
    }
}

std::string buildErrorResultString(int32_t testType, int32_t errorCode, const std::string& errorMessage) {
    std::ostringstream oss;
    oss << "\n!!!!! [" << getTestTypeName(testType) << "] Test Failed !!!!!" << std::endl;
    oss << "Error Code: " << errorCode << " (" << getErrorCodeName(errorCode) << ")" << std::endl;
    oss << "Message: " << errorMessage << std::endl;
    return oss.str();
}

std::string buildLlmResultString(const LlmResult& result) {
    std::ostringstream oss;
    oss << "\n===== " << getTestSummaryTitle(IRknnModelTestCallback::TEST_TYPE_LLM)
        << " Results Summary =====\n" << std::endl;
    oss << "Model: " << result.modelName << std::endl;
    oss << "DeviceID: " << result.deviceId << std::endl;
    oss << "LoadModelCost: " << result.loadModelCost << " ms" << std::endl;
    oss << "ModelMemory: " << result.modelMemory << " MB" << std::endl;
    oss << "TTFT: " << result.ttftMs << " ms" << std::endl;
    oss << "TPOT: " << result.tpot << " ms" << std::endl;
    oss << "Prefill: " << result.prefillPerSecond << " tokens/s" << std::endl;
    oss << "TPS: " << result.tps << " tokens/s" << std::endl;
    oss << "TotalTime: " << result.totalTime << " ms" << std::endl;
    oss << "TotalRuns: " << result.totalRuns << std::endl;
    oss << "\n=================================" << std::endl;
    return oss.str();
}

std::string buildVlmResultString(const VlmResult& result) {
    std::ostringstream oss;
    oss << "\n===== " << getTestSummaryTitle(IRknnModelTestCallback::TEST_TYPE_VLM)
        << " Results Summary =====\n" << std::endl;
    oss << "Model: " << result.modelName << std::endl;
    oss << "DeviceID: " << result.deviceId << std::endl;
    oss << "LoadVisionModelTime: " << result.loadVisionModelTime << " ms" << std::endl;
    oss << "LoadLLMModelTime: " << result.loadLlmModelTime << " ms" << std::endl;
    oss << "ModelMemory: " << result.modelMemory << " MB" << std::endl;
    oss << "Vision: " << result.visionTime << " ms" << std::endl;
    oss << "GenLen: " << result.genTokens << " tokens" << std::endl;
    oss << "TTFT: " << result.ttftMs << " ms" << std::endl;
    oss << "TPS: " << result.tps << " tokens/s" << std::endl;
    oss << "TotalTime: " << result.totalTime << " ms" << std::endl;
    oss << "TotalRuns: " << result.totalRuns << std::endl;
    oss << "\n=================================" << std::endl;
    return oss.str();
}

std::string buildCnnResultString(const CnnResult& result) {
    std::ostringstream oss;
    oss << "\n===== " << getTestSummaryTitle(IRknnModelTestCallback::TEST_TYPE_CNN)
        << " Results Summary =====\n" << std::endl;
    oss << "Model: " << result.modelName << std::endl;
    oss << "DeviceID: " << result.deviceId << std::endl;
    oss << "ModelMemory: " << result.modelMemory << " MB" << std::endl;
    oss << "InputFormat: " << result.inputFormat << std::endl;
    oss << "InferCnt: " << result.inferCnt << std::endl;
    oss << "TotalTime: " << result.totalTime << " ms" << std::endl;
    oss << "AvgCost: " << result.avgCost << " ms" << std::endl;
    oss << "AvgFPS: " << result.avgFps << std::endl;
    oss << "\n=================================" << std::endl;
    return oss.str();
}

TestResultData makeEmptyTestResultData() {
    return TestResultData::make<TestResultData::empty>(0);
}

TestResultData makeTestResultData(const LlmResult& result) {
    return TestResultData::make<TestResultData::llmResult>(result);
}

TestResultData makeTestResultData(const VlmResult& result) {
    return TestResultData::make<TestResultData::vlmResult>(result);
}

TestResultData makeTestResultData(const CnnResult& result) {
    return TestResultData::make<TestResultData::cnnResult>(result);
}

void notifyTestComplete(const std::shared_ptr<IRknnModelTestCallback>& callback,
                        int32_t testType,
                        int32_t errorCode,
                        const TestResultData& result,
                        const std::string& info) {
    if (!callback) {
        return;
    }

    auto status = callback->onTestComplete(testType, errorCode, result, info);
    if (!status.isOk()) {
        ALOGW("onTestComplete callback failed for testType=%s", getTestTypeName(testType));
    }
}

bool endsWithIni(const std::string& fileName) {
    if (fileName.size() < 4) {
        return false;
    }
    return fileName.compare(fileName.size() - 4, 4, ".ini") == 0;
}

std::string findFirstIniInDirectory(const std::string& dirPath) {
    if (dirPath.empty()) {
        return "";
    }

    DIR* dir = opendir(dirPath.c_str());
    if (!dir) {
        return "";
    }

    std::string foundPath;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        std::string name(entry->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        if (!endsWithIni(name)) {
            continue;
        }
        std::string candidate = joinPath(dirPath, name);
        if (isReadableRegularFile(candidate)) {
            foundPath = candidate;
            break;
        }
    }

    closedir(dir);
    return foundPath;
}

std::string resolvePromptIniPath(const VlmConfig& config) {
    if (isReadableRegularFile(config.promptIniPath)) {
        return config.promptIniPath;
    }

    std::vector<std::string> searchDirs;
    std::string visionDir = getDirectoryFromPath(config.visionModelPath);
    if (!visionDir.empty()) {
        searchDirs.push_back(visionDir);
    }
    std::string llmDir = getDirectoryFromPath(config.llmModelPath);
    if (!llmDir.empty() && llmDir != visionDir) {
        searchDirs.push_back(llmDir);
    }

    if (!config.promptIniPath.empty() && config.promptIniPath.front() != '/') {
        for (const auto& dir : searchDirs) {
            std::string combined = joinPath(dir, config.promptIniPath);
            if (isReadableRegularFile(combined)) {
                return combined;
            }
        }
    }

    for (const auto& dir : searchDirs) {
        std::string discovered = findFirstIniInDirectory(dir);
        if (!discovered.empty()) {
            return discovered;
        }
    }

    return "";
}

}

RknnModelTest::RknnModelTest() : mBusy(false) {
    ALOGI("RknnModelTest service created");
}

RknnModelTest::~RknnModelTest() {
    ALOGI("RknnModelTest service destroyed");
}

::ndk::ScopedAStatus RknnModelTest::runLlmTest(const LlmConfig& config,
                                                const ::ndk::ScopedFileDescriptor& modelFd,
                                                const ::ndk::ScopedFileDescriptor& weightFd,
                                                const ::ndk::ScopedFileDescriptor& tokenizerFd,
                                                const ::ndk::ScopedFileDescriptor& embeddingFd,
                                                const std::shared_ptr<IRknnModelTestCallback>& callback) {
    bool expected = false;
    if (!mBusy.compare_exchange_strong(expected, true)) {
        ALOGE("Service is busy with another test");
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    ::ndk::ScopedFileDescriptor workerModelFd;
    ::ndk::ScopedFileDescriptor workerWeightFd;
    ::ndk::ScopedFileDescriptor workerTokenizerFd;
    ::ndk::ScopedFileDescriptor workerEmbeddingFd;
    if (!duplicateIfNeeded("LLM model", modelFd, &workerModelFd) ||
        !duplicateIfNeeded("LLM weight", weightFd, &workerWeightFd) ||
        !duplicateIfNeeded("LLM tokenizer", tokenizerFd, &workerTokenizerFd) ||
        !duplicateIfNeeded("LLM embedding", embeddingFd, &workerEmbeddingFd)) {
        mBusy = false;
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-2);
    }

    std::thread([this,
                 config,
                 callback,
                 modelFd = std::move(workerModelFd),
                 weightFd = std::move(workerWeightFd),
                 tokenizerFd = std::move(workerTokenizerFd),
                 embeddingFd = std::move(workerEmbeddingFd)]() mutable {
        ALOGI("Starting LLM Test Thread");
        llmWorkerThread(config,
                        std::move(modelFd),
                        std::move(weightFd),
                        std::move(tokenizerFd),
                        std::move(embeddingFd),
                        callback);
        mBusy = false;
        ALOGI("LLM Test Thread Finished");
    }).detach();

    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnModelTest::runVlmTest(const VlmConfig& config,
                                                const ::ndk::ScopedFileDescriptor& visionModelFd,
                                                const ::ndk::ScopedFileDescriptor& visionWeightFd,
                                                const ::ndk::ScopedFileDescriptor& llmModelFd,
                                                const ::ndk::ScopedFileDescriptor& llmWeightFd,
                                                const ::ndk::ScopedFileDescriptor& tokenizerFd,
                                                const ::ndk::ScopedFileDescriptor& embeddingFd,
                                                const ::ndk::ScopedFileDescriptor& imageFd,
                                                const ::ndk::ScopedFileDescriptor& promptIniFd,
                                                const std::shared_ptr<IRknnModelTestCallback>& callback) {
    bool expected = false;
    if (!mBusy.compare_exchange_strong(expected, true)) {
        ALOGE("Service is busy with another test");
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    ::ndk::ScopedFileDescriptor workerVisionModelFd;
    ::ndk::ScopedFileDescriptor workerVisionWeightFd;
    ::ndk::ScopedFileDescriptor workerLlmModelFd;
    ::ndk::ScopedFileDescriptor workerLlmWeightFd;
    ::ndk::ScopedFileDescriptor workerTokenizerFd;
    ::ndk::ScopedFileDescriptor workerEmbeddingFd;
    ::ndk::ScopedFileDescriptor workerImageFd;
    ::ndk::ScopedFileDescriptor workerPromptIniFd;
    if (!duplicateIfNeeded("VLM vision model", visionModelFd, &workerVisionModelFd) ||
        !duplicateIfNeeded("VLM vision weight", visionWeightFd, &workerVisionWeightFd) ||
        !duplicateIfNeeded("VLM LLM model", llmModelFd, &workerLlmModelFd) ||
        !duplicateIfNeeded("VLM LLM weight", llmWeightFd, &workerLlmWeightFd) ||
        !duplicateIfNeeded("VLM tokenizer", tokenizerFd, &workerTokenizerFd) ||
        !duplicateIfNeeded("VLM embedding", embeddingFd, &workerEmbeddingFd) ||
        !duplicateIfNeeded("VLM image", imageFd, &workerImageFd) ||
        !duplicateIfNeeded("VLM prompt ini", promptIniFd, &workerPromptIniFd)) {
        mBusy = false;
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-2);
    }

    std::thread([this,
                 config,
                 callback,
                 visionModelFd = std::move(workerVisionModelFd),
                 visionWeightFd = std::move(workerVisionWeightFd),
                 llmModelFd = std::move(workerLlmModelFd),
                 llmWeightFd = std::move(workerLlmWeightFd),
                 tokenizerFd = std::move(workerTokenizerFd),
                 embeddingFd = std::move(workerEmbeddingFd),
                 imageFd = std::move(workerImageFd),
                 promptIniFd = std::move(workerPromptIniFd)]() mutable {
        ALOGI("Starting VLM Test Thread");
        vlmWorkerThread(config,
                        std::move(visionModelFd),
                        std::move(visionWeightFd),
                        std::move(llmModelFd),
                        std::move(llmWeightFd),
                        std::move(tokenizerFd),
                        std::move(embeddingFd),
                        std::move(imageFd),
                        std::move(promptIniFd),
                        callback);
        mBusy = false;
        ALOGI("VLM Test Thread Finished");
    }).detach();

    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnModelTest::runCnnTest(const CnnConfig& config,
                                                const ::ndk::ScopedFileDescriptor& modelFd,
                                                const ::ndk::ScopedFileDescriptor& weightFd,
                                                const ::ndk::ScopedFileDescriptor& imageFd,
                                                const std::shared_ptr<IRknnModelTestCallback>& callback) {
    bool expected = false;
    if (!mBusy.compare_exchange_strong(expected, true)) {
        ALOGE("Service is busy with another test");
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    ::ndk::ScopedFileDescriptor workerModelFd;
    ::ndk::ScopedFileDescriptor workerWeightFd;
    ::ndk::ScopedFileDescriptor workerImageFd;
    if (!duplicateIfNeeded("CNN model", modelFd, &workerModelFd) ||
        !duplicateIfNeeded("CNN weight", weightFd, &workerWeightFd) ||
        !duplicateIfNeeded("CNN image", imageFd, &workerImageFd)) {
        mBusy = false;
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-2);
    }

    std::thread([this,
                 config,
                 callback,
                 modelFd = std::move(workerModelFd),
                 weightFd = std::move(workerWeightFd),
                 imageFd = std::move(workerImageFd)]() mutable {
        ALOGI("Starting CNN Test Thread");
        cnnWorkerThread(config,
                        std::move(modelFd),
                        std::move(weightFd),
                        std::move(imageFd),
                        callback);
        mBusy = false;
        ALOGI("CNN Test Thread Finished");
    }).detach();

    return ::ndk::ScopedAStatus::ok();
}

void RknnModelTest::llmWorkerThread(LlmConfig config,
                                     ::ndk::ScopedFileDescriptor modelFd,
                                     ::ndk::ScopedFileDescriptor weightFd,
                                     ::ndk::ScopedFileDescriptor tokenizerFd,
                                     ::ndk::ScopedFileDescriptor embeddingFd,
                                     std::shared_ptr<IRknnModelTestCallback> callback) {
    auto reportProgress = [&](int32_t progressCode) {
        callback->onProgress(IRknnModelTestCallback::TEST_TYPE_LLM, progressCode);
    };
    auto reportError = [&](int32_t errorCode, const std::string& errorMessage) {
        notifyTestComplete(callback,
                           IRknnModelTestCallback::TEST_TYPE_LLM,
                           errorCode,
                           makeEmptyTestResultData(),
                           buildErrorResultString(IRknnModelTestCallback::TEST_TYPE_LLM, errorCode, errorMessage));
    };

    const std::string effectiveModelPath = resolveEffectivePath(config.modelPath, modelFd);
    const std::string effectiveWeightPath = resolveEffectivePath(config.weightPath, weightFd);
    const std::string effectiveTokenizerPath = resolveEffectivePath(config.tokenizerPath, tokenizerFd);
    const std::string effectiveEmbeddingPath = resolveEffectivePath(config.embeddingPath, embeddingFd);

    ALOGD("Preparing LLM Config");

    ALOGD("Config paths:");
    ALOGD("  modelPath: %s", config.modelPath.c_str());
    ALOGD("  modelFdPath: %s", hasValidFileDescriptor(modelFd) ? effectiveModelPath.c_str() : "(not provided)");
    ALOGD("  weightPath: %s", config.weightPath.c_str());
    ALOGD("  weightFdPath: %s", hasValidFileDescriptor(weightFd) ? effectiveWeightPath.c_str() : "(not provided)");
    ALOGD("  tokenizerPath: %s", config.tokenizerPath.c_str());
    ALOGD("  tokenizerFdPath: %s", hasValidFileDescriptor(tokenizerFd) ? effectiveTokenizerPath.c_str() : "(not provided)");
    ALOGD("  embeddingPath: %s", config.embeddingPath.c_str());
    ALOGD("  embeddingFdPath: %s", hasValidFileDescriptor(embeddingFd) ? effectiveEmbeddingPath.c_str() : "(not provided)");
    ALOGD("  coreMask: 0x%x", config.coreMask);
    ALOGD("  maxContextLen: %d", config.maxContextLen);
    ALOGD("  maxNewTokens: %d", config.maxNewTokens);
    ALOGD("  cntLoop: %d", config.cntLoop);
    ALOGD("  deviceId: %d", config.deviceId);

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_START);

    if (effectiveModelPath.empty() || effectiveWeightPath.empty() ||
        effectiveTokenizerPath.empty() || effectiveEmbeddingPath.empty()) {
        ALOGE("Missing or empty required paths/fds for LLM test");
        reportError(IRknnModelTestCallback::ERROR_CODE_MISSING_PATH, "Missing or empty required paths or fds");
        return;
    }

    std::string fileError;
    if (!isReadableRegularFile(effectiveModelPath, &fileError)) {
        ALOGE("Model file check failed: %s, reason: %s", effectiveModelPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_MODEL_NOT_FOUND, "Model file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveWeightPath, &fileError)) {
        ALOGE("Weight file check failed: %s, reason: %s", effectiveWeightPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_WEIGHT_NOT_FOUND, "Weight file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveTokenizerPath, &fileError)) {
        ALOGE("Tokenizer file check failed: %s, reason: %s", effectiveTokenizerPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_TOKENIZER_NOT_FOUND, "Tokenizer file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveEmbeddingPath, &fileError)) {
        ALOGE("Embedding file check failed: %s, reason: %s", effectiveEmbeddingPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_EMBEDDING_NOT_FOUND, "Embedding file is not readable: " + fileError);
        return;
    }

    RKNN3LLMTestConfig c_config = {};
    c_config.model_path = effectiveModelPath.c_str();
    c_config.weight_path = effectiveWeightPath.c_str();
    c_config.tokenizer_path = effectiveTokenizerPath.c_str();
    c_config.embedding_path = effectiveEmbeddingPath.c_str();
    c_config.core_mask = static_cast<uint32_t>(config.coreMask);
    c_config.max_context_len = config.maxContextLen;
    c_config.n_input_tokens = config.nInputTokens;
    c_config.max_new_tokens = config.maxNewTokens;
    c_config.cnt_loop = static_cast<uint32_t>(config.cntLoop);
    c_config.time_loop = config.timeLoop;
    c_config.device_id = static_cast<uint32_t>(config.deviceId);
    if (c_config.time_loop > 0.0f) {
        c_config.cnt_loop = 1;
    }
    ALOGI("LLM run params: cnt_loop=%u time_loop=%.6f h device_id=%u", c_config.cnt_loop, c_config.time_loop, c_config.device_id);

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_LOADING_MODEL);
    ALOGD("Calling rknn3_llm_test_init");
    if (rknn3_llm_test_init(&c_config) != 0) {
        ALOGE("rknn3_llm_test_init failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_INIT_FAILED, "LLM Test Init Failed");
        return;
    }

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_RUNNING);
    ALOGD("Calling rknn3_llm_test_run");
    if (rknn3_llm_test_run() != 0) {
        ALOGE("rknn3_llm_test_run failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_RUN_FAILED, "LLM Test Run Failed");
        rknn3_llm_test_destroy();
        return;
    }

    RKNN3LLMTestResult c_result = {};
    ALOGD("Calling rknn3_llm_test_get_result");
    if (rknn3_llm_test_get_result(&c_result) == 0) {
        LlmResult result;
        result.ttftMs = c_result.ttft_ms;
        result.tpot = c_result.tpot;
        result.prefillPerSecond = c_result.prefill_per_second;
        result.tps = c_result.tps;
        result.totalTime = c_result.total_time;
        result.totalRuns = c_result.total_runs;
        result.loadModelCost = c_result.load_model_cost_ms;
        result.modelMemory = c_result.model_memory_mb;
        result.modelName = selectDisplayModelName(c_result.model_name,
                                                  config.modelPath,
                                                  effectiveModelPath,
                                                  ".rknn");
        result.deviceId = c_result.device_id;

        TestResultData testResult = makeTestResultData(result);
        reportProgress(IRknnModelTestCallback::PROGRESS_CODE_COMPLETE);
        ALOGI("LLM Test Completed Successfully. Total Time: %.2f", result.totalTime);
        notifyTestComplete(callback,
                           IRknnModelTestCallback::TEST_TYPE_LLM,
                           kTestSuccessCode,
                           testResult,
                           buildLlmResultString(result));
    } else {
        ALOGE("rknn3_llm_test_get_result failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_GET_RESULT_FAILED, "LLM Get Result Failed");
    }

    rknn3_llm_test_destroy();
}

void RknnModelTest::vlmWorkerThread(VlmConfig config,
                                     ::ndk::ScopedFileDescriptor visionModelFd,
                                     ::ndk::ScopedFileDescriptor visionWeightFd,
                                     ::ndk::ScopedFileDescriptor llmModelFd,
                                     ::ndk::ScopedFileDescriptor llmWeightFd,
                                     ::ndk::ScopedFileDescriptor tokenizerFd,
                                     ::ndk::ScopedFileDescriptor embeddingFd,
                                     ::ndk::ScopedFileDescriptor imageFd,
                                     ::ndk::ScopedFileDescriptor promptIniFd,
                                     std::shared_ptr<IRknnModelTestCallback> callback) {
    auto reportProgress = [&](int32_t progressCode) {
        callback->onProgress(IRknnModelTestCallback::TEST_TYPE_VLM, progressCode);
    };
    auto reportError = [&](int32_t errorCode, const std::string& errorMessage) {
        notifyTestComplete(callback,
                           IRknnModelTestCallback::TEST_TYPE_VLM,
                           errorCode,
                           makeEmptyTestResultData(),
                           buildErrorResultString(IRknnModelTestCallback::TEST_TYPE_VLM, errorCode, errorMessage));
    };

    const std::string effectiveVisionModelPath = resolveEffectivePath(config.visionModelPath, visionModelFd);
    const std::string effectiveVisionWeightPath = resolveEffectivePath(config.visionWeightPath, visionWeightFd);
    const std::string effectiveLlmModelPath = resolveEffectivePath(config.llmModelPath, llmModelFd);
    const std::string effectiveLlmWeightPath = resolveEffectivePath(config.llmWeightPath, llmWeightFd);
    const std::string effectiveTokenizerPath = resolveEffectivePath(config.tokenizerPath, tokenizerFd);
    const std::string effectiveEmbeddingPath = resolveEffectivePath(config.embeddingPath, embeddingFd);
    const std::string effectiveImagePath = resolveEffectivePath(config.imagePath, imageFd);
    const std::string effectivePromptIniPath = resolveEffectivePath(config.promptIniPath, promptIniFd);

    ALOGD("Preparing VLM Config");

    ALOGD("Config paths:");
    ALOGD("  visionModelPath: %s", config.visionModelPath.c_str());
    ALOGD("  visionModelFdPath: %s", hasValidFileDescriptor(visionModelFd) ? effectiveVisionModelPath.c_str() : "(not provided)");
    ALOGD("  visionWeightPath: %s", config.visionWeightPath.c_str());
    ALOGD("  visionWeightFdPath: %s", hasValidFileDescriptor(visionWeightFd) ? effectiveVisionWeightPath.c_str() : "(not provided)");
    ALOGD("  llmModelPath: %s", config.llmModelPath.c_str());
    ALOGD("  llmModelFdPath: %s", hasValidFileDescriptor(llmModelFd) ? effectiveLlmModelPath.c_str() : "(not provided)");
    ALOGD("  llmWeightPath: %s", config.llmWeightPath.c_str());
    ALOGD("  llmWeightFdPath: %s", hasValidFileDescriptor(llmWeightFd) ? effectiveLlmWeightPath.c_str() : "(not provided)");
    ALOGD("  tokenizerPath: %s", config.tokenizerPath.c_str());
    ALOGD("  tokenizerFdPath: %s", hasValidFileDescriptor(tokenizerFd) ? effectiveTokenizerPath.c_str() : "(not provided)");
    ALOGD("  embeddingPath: %s", config.embeddingPath.c_str());
    ALOGD("  embeddingFdPath: %s", hasValidFileDescriptor(embeddingFd) ? effectiveEmbeddingPath.c_str() : "(not provided)");
    ALOGD("  imagePath: %s", config.imagePath.empty() ? "(random 640x640)" : config.imagePath.c_str());
    ALOGD("  imageFdPath: %s", hasValidFileDescriptor(imageFd) ? effectiveImagePath.c_str() : "(not provided)");
    ALOGD("  promptIniPath: %s", config.promptIniPath.c_str());
    ALOGD("  promptIniFdPath: %s", hasValidFileDescriptor(promptIniFd) ? effectivePromptIniPath.c_str() : "(not provided)");

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_START);

    if (effectiveVisionModelPath.empty() || effectiveVisionWeightPath.empty() ||
        effectiveLlmModelPath.empty() || effectiveLlmWeightPath.empty() ||
        effectiveTokenizerPath.empty() || effectiveEmbeddingPath.empty()) {
        ALOGE("Missing or empty required paths/fds for VLM test");
        reportError(IRknnModelTestCallback::ERROR_CODE_MISSING_PATH, "Missing or empty required paths or fds");
        return;
    }
    std::string fileError;
    if (!isReadableRegularFile(effectiveVisionModelPath, &fileError)) {
        ALOGE("Vision model file check failed: %s, reason: %s", effectiveVisionModelPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_MODEL_NOT_FOUND, "Vision model file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveVisionWeightPath, &fileError)) {
        ALOGE("Vision weight file check failed: %s, reason: %s", effectiveVisionWeightPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_WEIGHT_NOT_FOUND, "Vision weight file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveLlmModelPath, &fileError)) {
        ALOGE("LLM model file check failed: %s, reason: %s", effectiveLlmModelPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_MODEL_NOT_FOUND, "LLM model file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveLlmWeightPath, &fileError)) {
        ALOGE("LLM weight file check failed: %s, reason: %s", effectiveLlmWeightPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_WEIGHT_NOT_FOUND, "LLM weight file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveTokenizerPath, &fileError)) {
        ALOGE("Tokenizer file check failed: %s, reason: %s", effectiveTokenizerPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_TOKENIZER_NOT_FOUND, "Tokenizer file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveEmbeddingPath, &fileError)) {
        ALOGE("Embedding file check failed: %s, reason: %s", effectiveEmbeddingPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_EMBEDDING_NOT_FOUND, "Embedding file is not readable: " + fileError);
        return;
    }
    if (!effectiveImagePath.empty() && !isReadableRegularFile(effectiveImagePath, &fileError)) {
        ALOGE("Image file check failed: %s, reason: %s", effectiveImagePath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_IMAGE_NOT_FOUND, "Image file is not readable: " + fileError);
        return;
    }

    uint32_t visionCoreMask = config.visionCoreMask > 0 ? static_cast<uint32_t>(config.visionCoreMask) : 0xff;
    uint32_t llmCoreMask = config.llmCoreMask > 0 ? static_cast<uint32_t>(config.llmCoreMask) : 0xff;
    std::string resolvedPromptIni = effectivePromptIniPath;
    if (resolvedPromptIni.empty()) {
        resolvedPromptIni = resolvePromptIniPath(config);
    }
    if (resolvedPromptIni.empty() || !isReadableRegularFile(resolvedPromptIni, &fileError)) {
        ALOGE("VLM prompt ini not found or unreadable. input=%s effective=%s reason=%s",
              config.promptIniPath.c_str(),
              resolvedPromptIni.empty() ? "(empty)" : resolvedPromptIni.c_str(),
              fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_PROMPT_INI_NOT_FOUND, "VLM prompt ini not found or unreadable");
        return;
    }
    ALOGI("Using VLM prompt ini: %s", resolvedPromptIni.c_str());

    RKNN3VLMTestConfig c_config = {};
    c_config.vision_model_path = effectiveVisionModelPath.c_str();
    c_config.vision_weight_path = effectiveVisionWeightPath.c_str();
    c_config.llm_model_path = effectiveLlmModelPath.c_str();
    c_config.llm_weight_path = effectiveLlmWeightPath.c_str();
    c_config.tokenizer_path = effectiveTokenizerPath.c_str();
    c_config.embedding_path = effectiveEmbeddingPath.c_str();
    c_config.vision_core_mask = visionCoreMask;
    c_config.llm_core_mask = llmCoreMask;
    c_config.image_path = effectiveImagePath.empty() ? nullptr : effectiveImagePath.c_str();
    c_config.prompt_ini_path = resolvedPromptIni.c_str();
    c_config.vision_loop = static_cast<uint32_t>(config.visionLoop);
    c_config.llm_loop = static_cast<uint32_t>(config.llmLoop);
    c_config.time_loop = config.timeLoop;
    c_config.device_id = static_cast<uint32_t>(config.deviceId);
    if (c_config.time_loop > 0.0f) {
        c_config.vision_loop = 1;
        c_config.llm_loop = 1;
    }
    ALOGI("VLM run params: vision_loop=%u llm_loop=%u time_loop=%.6f h device_id=%u",
          c_config.vision_loop, c_config.llm_loop, c_config.time_loop, c_config.device_id);
    ALOGI("VLM core masks: vision=0x%x llm=0x%x", c_config.vision_core_mask, c_config.llm_core_mask);

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_LOADING_MODEL);
    ALOGD("Calling rknn3_vlm_test_init");
    if (rknn3_vlm_test_init(&c_config) != 0) {
        ALOGE("rknn3_vlm_test_init failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_INIT_FAILED, "VLM Test Init Failed");
        return;
    }

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_RUNNING);
    ALOGD("Calling rknn3_vlm_test_run");
    if (rknn3_vlm_test_run() != 0) {
        ALOGE("rknn3_vlm_test_run failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_RUN_FAILED, "VLM Test Run Failed");
        rknn3_vlm_test_destroy();
        return;
    }

    RKNN3VLMTestResult c_result = {};
    ALOGD("Calling rknn3_vlm_test_get_result");
    if (rknn3_vlm_test_get_result(&c_result) == 0) {
        VlmResult result;
        result.visionTime = c_result.vision_time;
        result.genTokens = c_result.gen_tokens;
        result.ttftMs = c_result.ttft_ms;
        result.tps = c_result.tps;
        result.totalTime = c_result.total_time;
        result.totalRuns = c_result.total_runs;
        result.loadVisionModelTime = c_result.load_vision_model_ms;
        result.loadLlmModelTime = c_result.load_llm_model_ms;
        result.modelMemory = c_result.model_memory_mb;
        if (result.totalRuns <= 0 && config.timeLoop <= 0.0f) {
            int configuredRuns = (config.visionLoop > config.llmLoop) ? config.visionLoop : config.llmLoop;
            if (configuredRuns > 0) {
                result.totalRuns = configuredRuns;
            }
        }
        result.modelName = selectDisplayModelName(c_result.model_name,
                                                  config.llmModelPath,
                                                  effectiveLlmModelPath,
                                                  ".rknn");
        result.deviceId = c_result.device_id;

        TestResultData testResult = makeTestResultData(result);
        reportProgress(IRknnModelTestCallback::PROGRESS_CODE_COMPLETE);
        ALOGI("VLM Test Completed Successfully. Total Time: %.2f", result.totalTime);
        notifyTestComplete(callback,
                           IRknnModelTestCallback::TEST_TYPE_VLM,
                           kTestSuccessCode,
                           testResult,
                           buildVlmResultString(result));
    } else {
        ALOGE("rknn3_vlm_test_get_result failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_GET_RESULT_FAILED, "VLM Get Result Failed");
    }

    rknn3_vlm_test_destroy();
}

void RknnModelTest::cnnWorkerThread(CnnConfig config,
                                     ::ndk::ScopedFileDescriptor modelFd,
                                     ::ndk::ScopedFileDescriptor weightFd,
                                     ::ndk::ScopedFileDescriptor imageFd,
                                     std::shared_ptr<IRknnModelTestCallback> callback) {
    auto reportProgress = [&](int32_t progressCode) {
        callback->onProgress(IRknnModelTestCallback::TEST_TYPE_CNN, progressCode);
    };
    auto reportError = [&](int32_t errorCode, const std::string& errorMessage) {
        notifyTestComplete(callback,
                           IRknnModelTestCallback::TEST_TYPE_CNN,
                           errorCode,
                           makeEmptyTestResultData(),
                           buildErrorResultString(IRknnModelTestCallback::TEST_TYPE_CNN, errorCode, errorMessage));
    };

    const std::string effectiveModelPath = resolveEffectivePath(config.modelPath, modelFd);
    const std::string effectiveWeightPath = resolveEffectivePath(config.weightPath, weightFd);
    const std::string effectiveImagePath = resolveEffectivePath(config.imagePath, imageFd);

    ALOGD("Preparing CNN Config");

    ALOGD("Config paths:");
    ALOGD("  modelPath: %s", config.modelPath.c_str());
    ALOGD("  modelFdPath: %s", hasValidFileDescriptor(modelFd) ? effectiveModelPath.c_str() : "(not provided)");
    ALOGD("  weightPath: %s", config.weightPath.c_str());
    ALOGD("  weightFdPath: %s", hasValidFileDescriptor(weightFd) ? effectiveWeightPath.c_str() : "(not provided)");
    ALOGD("  imagePath: %s", config.imagePath.empty() ? "(random 640x640)" : config.imagePath.c_str());
    ALOGD("  imageFdPath: %s", hasValidFileDescriptor(imageFd) ? effectiveImagePath.c_str() : "(not provided)");
    ALOGD("  coreMask: 0x%x", config.coreMask);
    ALOGD("  cntLoop: %d", config.cntLoop);
    ALOGD("  timeLoop: %f", config.timeLoop);
    ALOGD("  deviceId: %d", config.deviceId);
    ALOGD("  yuvInput: %d", config.yuvInput);

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_START);

    if (effectiveModelPath.empty() || effectiveWeightPath.empty()) {
        ALOGE("Missing or empty required paths/fds for CNN test");
        reportError(IRknnModelTestCallback::ERROR_CODE_MISSING_PATH, "Missing or empty required paths or fds");
        return;
    }

    std::string fileError;
    if (!isReadableRegularFile(effectiveModelPath, &fileError)) {
        ALOGE("Model file check failed: %s, reason: %s", effectiveModelPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_MODEL_NOT_FOUND, "Model file is not readable: " + fileError);
        return;
    }
    if (!isReadableRegularFile(effectiveWeightPath, &fileError)) {
        ALOGE("Weight file check failed: %s, reason: %s", effectiveWeightPath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_WEIGHT_NOT_FOUND, "Weight file is not readable: " + fileError);
        return;
    }
    if (!effectiveImagePath.empty() && !isReadableRegularFile(effectiveImagePath, &fileError)) {
        ALOGE("Image file check failed: %s, reason: %s", effectiveImagePath.c_str(), fileError.c_str());
        reportError(IRknnModelTestCallback::ERROR_CODE_IMAGE_NOT_FOUND, "Image file is not readable: " + fileError);
        return;
    }

    RKNN3CNNTestConfig c_config = {};
    c_config.model_path = effectiveModelPath.c_str();
    c_config.weight_path = effectiveWeightPath.c_str();
    c_config.core_mask = static_cast<uint32_t>(config.coreMask);
    c_config.cnt_loop = static_cast<uint32_t>(config.cntLoop);
    c_config.time_loop = config.timeLoop;
    c_config.device_id = static_cast<uint32_t>(config.deviceId);
    c_config.image_path = effectiveImagePath.empty() ? nullptr : effectiveImagePath.c_str();
    c_config.yuv_input = config.yuvInput ? 1 : 0;
    if (c_config.time_loop > 0.0f) {
        c_config.cnt_loop = 1;
    }
    ALOGI("CNN run params: cnt_loop=%u time_loop=%.6f h device_id=%u yuv=%d",
          c_config.cnt_loop, c_config.time_loop, c_config.device_id, c_config.yuv_input);

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_LOADING_MODEL);
    ALOGD("Calling rknn3_cnn_test_init");
    if (rknn3_cnn_test_init(&c_config) != 0) {
        ALOGE("rknn3_cnn_test_init failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_INIT_FAILED, "CNN Test Init Failed");
        return;
    }

    reportProgress(IRknnModelTestCallback::PROGRESS_CODE_RUNNING);
    ALOGD("Calling rknn3_cnn_test_run");
    if (rknn3_cnn_test_run() != 0) {
        ALOGE("rknn3_cnn_test_run failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_RUN_FAILED, "CNN Test Run Failed");
        rknn3_cnn_test_destroy();
        return;
    }

    RKNN3CNNTestResult c_result = {};
    ALOGD("Calling rknn3_cnn_test_get_result");
    if (rknn3_cnn_test_get_result(&c_result) == 0) {
        CnnResult result;
        result.totalTime = c_result.total_time;
        result.avgCost = c_result.avg_cost;
        result.avgFps = c_result.avg_fps;
        result.modelMemory = c_result.model_memory_mb;
        result.inferCnt = c_result.infer_cnt;
        result.modelName = selectDisplayModelName(c_result.model_name,
                                                  config.modelPath,
                                                  effectiveModelPath,
                                                  ".rknn");
        result.deviceId = c_result.device_id;
        result.inputFormat = c_result.input_format;

        TestResultData testResult = makeTestResultData(result);
        reportProgress(IRknnModelTestCallback::PROGRESS_CODE_COMPLETE);
        ALOGI("CNN Test Completed Successfully. InferCnt: %d, AvgFPS: %.2f", result.inferCnt, result.avgFps);
        notifyTestComplete(callback,
                           IRknnModelTestCallback::TEST_TYPE_CNN,
                           kTestSuccessCode,
                           testResult,
                           buildCnnResultString(result));
    } else {
        ALOGE("rknn3_cnn_test_get_result failed");
        reportError(IRknnModelTestCallback::ERROR_CODE_GET_RESULT_FAILED, "CNN Get Result Failed");
    }

    rknn3_cnn_test_destroy();
}

} // namespace impl
} // namespace rknnmodeltest
} // namespace aidl
} // namespace rockchip
} // namespace aidl
