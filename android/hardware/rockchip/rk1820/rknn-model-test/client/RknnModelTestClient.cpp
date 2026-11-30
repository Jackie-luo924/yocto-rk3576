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

#define LOG_TAG "RknnModelTestClient"

#include <aidl/rockchip/aidl/rknnmodeltest/IRknnModelTest.h>
#include <aidl/rockchip/aidl/rknnmodeltest/IRknnModelTestCallback.h>
#include <aidl/rockchip/aidl/rknnmodeltest/BnRknnModelTestCallback.h>
#include <aidl/rockchip/aidl/rknnmodeltest/CnnConfig.h>
#include <aidl/rockchip/aidl/rknnmodeltest/LlmConfig.h>
#include <aidl/rockchip/aidl/rknnmodeltest/VlmConfig.h>
#include <aidl/rockchip/aidl/rknnmodeltest/TestResultData.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <utils/Log.h>

#include <atomic>
#include <iostream>
#include <string>
#include <future>
#include <getopt.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

using aidl::rockchip::aidl::rknnmodeltest::IRknnModelTest;
using aidl::rockchip::aidl::rknnmodeltest::IRknnModelTestCallback;
using aidl::rockchip::aidl::rknnmodeltest::BnRknnModelTestCallback;
using aidl::rockchip::aidl::rknnmodeltest::CnnConfig;
using aidl::rockchip::aidl::rknnmodeltest::LlmConfig;
using aidl::rockchip::aidl::rknnmodeltest::VlmConfig;
using aidl::rockchip::aidl::rknnmodeltest::TestResultData;
using ndk::ScopedAStatus;
using ndk::ScopedFileDescriptor;

namespace {

ScopedFileDescriptor openReadOnlyFd(const std::string& path, const char* label) {
    if (path.empty()) {
        return ScopedFileDescriptor();
    }

    int fd = TEMP_FAILURE_RETRY(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (fd < 0) {
        ALOGE("Failed to open %s: %s, errno=%d(%s)", label, path.c_str(), errno, strerror(errno));
        return ScopedFileDescriptor();
    }

    return ScopedFileDescriptor(fd);
}

bool isReadableRegularFile(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    struct stat st = {};
    if (stat(path.c_str(), &st) != 0) {
        return false;
    }
    return S_ISREG(st.st_mode);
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

    std::string visionDir = getDirectoryFromPath(config.visionModelPath);
    std::string llmDir = getDirectoryFromPath(config.llmModelPath);

    if (!config.promptIniPath.empty() && config.promptIniPath.front() != '/') {
        if (!visionDir.empty()) {
            std::string combined = joinPath(visionDir, config.promptIniPath);
            if (isReadableRegularFile(combined)) {
                return combined;
            }
        }
        if (!llmDir.empty() && llmDir != visionDir) {
            std::string combined = joinPath(llmDir, config.promptIniPath);
            if (isReadableRegularFile(combined)) {
                return combined;
            }
        }
    }

    if (!visionDir.empty()) {
        std::string discovered = findFirstIniInDirectory(visionDir);
        if (!discovered.empty()) {
            return discovered;
        }
    }
    if (!llmDir.empty() && llmDir != visionDir) {
        std::string discovered = findFirstIniInDirectory(llmDir);
        if (!discovered.empty()) {
            return discovered;
        }
    }

    return "";
}

const char* getTestTypeName(int32_t testType) {
    switch (testType) {
        case IRknnModelTestCallback::TEST_TYPE_LLM:
            return "LLM";
        case IRknnModelTestCallback::TEST_TYPE_VLM:
            return "VLM";
        case IRknnModelTestCallback::TEST_TYPE_CNN:
            return "CNN";
        default:
            return "Unknown";
    }
}

const char* getProgressName(int32_t progressCode) {
    switch (progressCode) {
        case IRknnModelTestCallback::PROGRESS_CODE_START:
            return "Starting";
        case IRknnModelTestCallback::PROGRESS_CODE_LOADING_MODEL:
            return "Loading Model";
        case IRknnModelTestCallback::PROGRESS_CODE_RUNNING:
            return "Running";
        case IRknnModelTestCallback::PROGRESS_CODE_COMPLETE:
            return "Complete";
        default:
            return "Unknown";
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

}

// Callback implementation to receive results from the service
class RknnModelTestCallback : public BnRknnModelTestCallback {
public:
    std::promise<void> mPromise;

    ScopedAStatus onProgress(int32_t testType, int32_t progressCode) override {
        const char* type = getTestTypeName(testType);
        const char* stage = getProgressName(progressCode);

        ALOGI("onProgress: [%s] %s (code=%d)", type, stage, progressCode);
        std::cout << "[" << type << "] " << stage << "..." << std::endl;
        return ScopedAStatus::ok();
    }

    ScopedAStatus onTestComplete(int32_t testType,
                                 int32_t errorCode,
                                 const TestResultData& result,
                                 const std::string& info) override {
        (void)result;
        const char* type = getTestTypeName(testType);
        const char* errorName = getErrorCodeName(errorCode);

        mLastInfo = info;
        if (errorCode == 0) {
            ALOGI("onTestComplete: [%s] success", type);
            std::cout << mLastInfo;
            if (mLastInfo.empty() || mLastInfo.back() != '\n') {
                std::cout << std::endl;
            }
        } else {
            ALOGE("onTestComplete: [%s] code=%d(%s)", type, errorCode, errorName);
            std::cerr << mLastInfo;
            if (mLastInfo.empty() || mLastInfo.back() != '\n') {
                std::cerr << std::endl;
            }
        }

        finishOnce();
        return ScopedAStatus::ok();
    }

private:
    void finishOnce() {
        bool expected = false;
        if (mResultDelivered.compare_exchange_strong(expected, true)) {
            mPromise.set_value();
        }
    }

    std::atomic<bool> mResultDelivered{false};
    std::string mLastInfo;
};

void printUsage(const char* progName) {
    std::cout << "Usage: " << progName << " <command> [options]" << std::endl;
    std::cout << "Commands:" << std::endl;
    std::cout << "  llm [options]" << std::endl;
    std::cout << "    -m, --model <path>       LLM model path (required; client opens fd)" << std::endl;
    std::cout << "    -w, --weight <path>      Weight path (required; client opens fd)" << std::endl;
    std::cout << "    -t, --tokenizer <path>   Tokenizer path (required; client opens fd)" << std::endl;
    std::cout << "    -e, --embedding <path>   Embedding path (required; client opens fd)" << std::endl;
    std::cout << "    -l, --loop <num>         Test loops (default: 1)" << std::endl;
    std::cout << "    -T, --time <hours>       Time loop duration (hours)" << std::endl;
    std::cout << "    -c, --core <mask>        Core mask (default: 0xff)" << std::endl;
    std::cout << "    -d, --device <id>        Device ID (default: 0)" << std::endl;
    std::cout << "    --ctx_len <len>          Max context length (default: 128)" << std::endl;
    std::cout << "    --max_new <len>          Max new tokens (default: 128)" << std::endl;
    std::cout << std::endl;
    std::cout << "  vlm [options]" << std::endl;
    std::cout << "    -m, --vision_model <path> Vision model path (required; client opens fd)" << std::endl;
    std::cout << "    -w, --vision_weight <path> Vision weight path (required; client opens fd)" << std::endl;
    std::cout << "    -M, --llm_model <path>    LLM model path (required; client opens fd)" << std::endl;
    std::cout << "    -W, --llm_weight <path>   LLM weight path (required; client opens fd)" << std::endl;
    std::cout << "    -t, --tokenizer <path>    Tokenizer path (required; client opens fd)" << std::endl;
    std::cout << "    -e, --embedding <path>    Embedding path (required; client opens fd)" << std::endl;
    std::cout << "    -i, --image <path>        Input image path (optional; uses random 640x640 image if omitted)" << std::endl;
    std::cout << "    -p, --prompt <path>       Prompt ini path (client opens fd; auto-discovery supported)" << std::endl;
    std::cout << "    -c, --vision_core <mask>  Vision core mask (default: 0xff)" << std::endl;
    std::cout << "    -C, --llm_core <mask>     LLM core mask (default: 0xff)" << std::endl;
    std::cout << "    -l, --vision_loop <num>   Vision loop count" << std::endl;
    std::cout << "    -L, --llm_loop <num>      LLM loop count" << std::endl;
    std::cout << "    -T, --time <hours>        Time loop duration (hours)" << std::endl;
    std::cout << "    -d, --device <id>         Device ID" << std::endl;
    std::cout << std::endl;
    std::cout << "  cnn [options]" << std::endl;
    std::cout << "    -m, --model <path>       CNN model path (required; client opens fd)" << std::endl;
    std::cout << "    -w, --weight <path>      Weight path (required; client opens fd)" << std::endl;
    std::cout << "    -i, --image <path>       Input image path (optional; client opens fd when set)" << std::endl;
    std::cout << "    -l, --loop <num>         Test loops (default: 1)" << std::endl;
    std::cout << "    -T, --time <hours>       Time loop duration (hours)" << std::endl;
    std::cout << "    -c, --core <mask>        Core mask (default: 0=auto)" << std::endl;
    std::cout << "    -d, --device <id>        Device ID (default: 0)" << std::endl;
    std::cout << "    -y, --yuv               Use YUV420SP_NV12 input (default: RGB888)" << std::endl;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        printUsage(argv[0]);
        return 1;
    }

    std::string command = argv[1];

    // Start thread pool
    ABinderProcess_startThreadPool();

    // Get service
    const std::string instance = std::string(IRknnModelTest::descriptor) + "/default";
    std::shared_ptr<IRknnModelTest> service = IRknnModelTest::fromBinder(ndk::SpAIBinder(AServiceManager_waitForService(instance.c_str())));

    if (!service) {
        ALOGE("Failed to get service: %s", instance.c_str());
        std::cerr << "Failed to connect to service: " << instance << std::endl;
        return 1;
    }

    std::shared_ptr<RknnModelTestCallback> callback = ndk::SharedRefBase::make<RknnModelTestCallback>();
    ScopedAStatus status;

    // Reset getopt
    optind = 2; // Skip program name and command

    if (command == "llm") {
        LlmConfig config;
        // Defaults
        config.cntLoop = 1;
        config.maxContextLen = 128;
        config.maxNewTokens = 64;
        config.deviceId = 0;
        config.coreMask = 0xff;
        config.timeLoop = 0.0f;
        config.nInputTokens = 0;

        struct option long_options[] = {
            {"model", required_argument, 0, 'm'},
            {"weight", required_argument, 0, 'w'},
            {"tokenizer", required_argument, 0, 't'},
            {"embedding", required_argument, 0, 'e'},
            {"loop", required_argument, 0, 'l'},
            {"time", required_argument, 0, 'T'},
            {"time_loop", required_argument, 0, 'T'},
            {"core", required_argument, 0, 'c'},
            {"device", required_argument, 0, 'd'},
            {"ctx_len", required_argument, 0, 1001},
            {"max_new", required_argument, 0, 1002},
            {0, 0, 0, 0}
        };

        int c;
        while ((c = getopt_long(argc, argv, "m:w:t:e:l:T:c:d:", long_options, nullptr)) != -1) {
            switch (c) {
                case 'm': config.modelPath = optarg; break;
                case 'w': config.weightPath = optarg; break;
                case 't': config.tokenizerPath = optarg; break;
                case 'e': config.embeddingPath = optarg; break;
                case 'l': config.cntLoop = std::stoi(optarg); break;
                case 'T': config.timeLoop = std::stof(optarg); break;
                case 'c': config.coreMask = static_cast<int32_t>(std::stoul(optarg, nullptr, 0)); break;
                case 'd': config.deviceId = std::stoi(optarg); break;
                case 1001: config.maxContextLen = std::stoi(optarg); break;
                case 1002: config.maxNewTokens = std::stoi(optarg); break;
                default: printUsage(argv[0]); return 1;
            }
        }

        if (config.modelPath.empty()) {
            std::cerr << "Error: LLM Model path is required (-m)" << std::endl;
            return 1;
        }
        if (config.weightPath.empty()) {
            std::cerr << "Error: Weight path is required (-w)" << std::endl;
            return 1;
        }
        if (config.tokenizerPath.empty()) {
            std::cerr << "Error: Tokenizer path is required (-t)" << std::endl;
            return 1;
        }
        if (config.embeddingPath.empty()) {
            std::cerr << "Error: Embedding path is required (-e)" << std::endl;
            return 1;
        }
        if (config.timeLoop > 0.0f) {
            config.cntLoop = 1;
        }

        ScopedFileDescriptor modelFd = openReadOnlyFd(config.modelPath, "LLM model");
        if (modelFd.get() < 0) {
            std::cerr << "Error: Failed to open model path: " << config.modelPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor weightFd = openReadOnlyFd(config.weightPath, "LLM weight");
        if (weightFd.get() < 0) {
            std::cerr << "Error: Failed to open weight path: " << config.weightPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor tokenizerFd = openReadOnlyFd(config.tokenizerPath, "LLM tokenizer");
        if (tokenizerFd.get() < 0) {
            std::cerr << "Error: Failed to open tokenizer path: " << config.tokenizerPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor embeddingFd = openReadOnlyFd(config.embeddingPath, "LLM embedding");
        if (embeddingFd.get() < 0) {
            std::cerr << "Error: Failed to open embedding path: " << config.embeddingPath << std::endl;
            return 1;
        }

        std::cout << "Starting LLM Test..." << std::endl;
        std::cout << "Model: " << config.modelPath << std::endl;
        status = service->runLlmTest(config, modelFd, weightFd, tokenizerFd, embeddingFd, callback);

    } else if (command == "vlm") {
        VlmConfig config;
        bool visionLoopSpecified = false;
        bool llmLoopSpecified = false;
        // Defaults
        config.visionLoop = 1;
        config.llmLoop = 1;
        config.deviceId = 0;
        config.visionCoreMask = 0xff;
        config.llmCoreMask = 0xff;
        config.timeLoop = 0.0f;

        struct option long_options[] = {
            {"vision_model", required_argument, 0, 'm'},
            {"vision_weight", required_argument, 0, 'w'},
            {"llm_model", required_argument, 0, 'M'},
            {"llm_weight", required_argument, 0, 'W'},
            {"tokenizer", required_argument, 0, 't'},
            {"embedding", required_argument, 0, 'e'},
            {"image", required_argument, 0, 'i'},
            {"prompt", required_argument, 0, 'p'},
            {"vision_core", required_argument, 0, 'c'},
            {"llm_core", required_argument, 0, 'C'},
            {"vision_loop", required_argument, 0, 'l'},
            {"llm_loop", required_argument, 0, 'L'},
            {"time", required_argument, 0, 'T'},
            {"time_loop", required_argument, 0, 'T'},
            {"device", required_argument, 0, 'd'},
            {0, 0, 0, 0}
        };

        int c;
        while ((c = getopt_long(argc, argv, "m:w:M:W:t:e:i:p:c:C:l:L:T:d:", long_options, nullptr)) != -1) {
            switch (c) {
                case 'm': config.visionModelPath = optarg; break;
                case 'w': config.visionWeightPath = optarg; break;
                case 'M': config.llmModelPath = optarg; break;
                case 'W': config.llmWeightPath = optarg; break;
                case 't': config.tokenizerPath = optarg; break;
                case 'e': config.embeddingPath = optarg; break;
                case 'i': config.imagePath = optarg; break;
                case 'p': config.promptIniPath = optarg; break;
                case 'c': config.visionCoreMask = static_cast<int32_t>(std::stoul(optarg, nullptr, 0)); break;
                case 'C': config.llmCoreMask = static_cast<int32_t>(std::stoul(optarg, nullptr, 0)); break;
                case 'l': config.visionLoop = std::stoi(optarg); visionLoopSpecified = true; break;
                case 'L': config.llmLoop = std::stoi(optarg); llmLoopSpecified = true; break;
                case 'T': config.timeLoop = std::stof(optarg); break;
                case 'd': config.deviceId = std::stoi(optarg); break;
                default: printUsage(argv[0]); return 1;
            }
        }

        if (visionLoopSpecified && !llmLoopSpecified) {
            config.llmLoop = config.visionLoop;
        } else if (!visionLoopSpecified && llmLoopSpecified) {
            config.visionLoop = config.llmLoop;
        }
        if (config.timeLoop > 0.0f) {
            config.visionLoop = 1;
            config.llmLoop = 1;
        }

        if (config.visionModelPath.empty()) {
            std::cerr << "Error: Vision Model path is required (-m)" << std::endl;
            return 1;
        }
        if (config.visionWeightPath.empty()) {
            std::cerr << "Error: Vision Weight path is required (-w)" << std::endl;
            return 1;
        }
        if (config.llmModelPath.empty()) {
            std::cerr << "Error: LLM Model path is required (-M)" << std::endl;
            return 1;
        }
        if (config.llmWeightPath.empty()) {
            std::cerr << "Error: LLM Weight path is required (-W)" << std::endl;
            return 1;
        }
        if (config.tokenizerPath.empty()) {
            std::cerr << "Error: Tokenizer path is required (-t)" << std::endl;
            return 1;
        }
        if (config.embeddingPath.empty()) {
            std::cerr << "Error: Embedding path is required (-e)" << std::endl;
            return 1;
        }

        std::string resolvedPromptIni = resolvePromptIniPath(config);
        if (resolvedPromptIni.empty()) {
            std::cerr << "Error: Prompt ini path is invalid and auto-discovery failed." << std::endl;
            std::cerr << "Please pass -p <ini_path>, or place one .ini in model directory." << std::endl;
            return 1;
        }
        config.promptIniPath = resolvedPromptIni;

        ScopedFileDescriptor visionModelFd = openReadOnlyFd(config.visionModelPath, "VLM vision model");
        if (visionModelFd.get() < 0) {
            std::cerr << "Error: Failed to open vision model path: " << config.visionModelPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor visionWeightFd = openReadOnlyFd(config.visionWeightPath, "VLM vision weight");
        if (visionWeightFd.get() < 0) {
            std::cerr << "Error: Failed to open vision weight path: " << config.visionWeightPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor llmModelFd = openReadOnlyFd(config.llmModelPath, "VLM llm model");
        if (llmModelFd.get() < 0) {
            std::cerr << "Error: Failed to open llm model path: " << config.llmModelPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor llmWeightFd = openReadOnlyFd(config.llmWeightPath, "VLM llm weight");
        if (llmWeightFd.get() < 0) {
            std::cerr << "Error: Failed to open llm weight path: " << config.llmWeightPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor tokenizerFd = openReadOnlyFd(config.tokenizerPath, "VLM tokenizer");
        if (tokenizerFd.get() < 0) {
            std::cerr << "Error: Failed to open tokenizer path: " << config.tokenizerPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor embeddingFd = openReadOnlyFd(config.embeddingPath, "VLM embedding");
        if (embeddingFd.get() < 0) {
            std::cerr << "Error: Failed to open embedding path: " << config.embeddingPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor imageFd;
        if (!config.imagePath.empty()) {
            imageFd = openReadOnlyFd(config.imagePath, "VLM image");
            if (imageFd.get() < 0) {
                std::cerr << "Error: Failed to open image path: " << config.imagePath << std::endl;
                return 1;
            }
        }
        ScopedFileDescriptor promptIniFd = openReadOnlyFd(config.promptIniPath, "VLM prompt ini");
        if (promptIniFd.get() < 0) {
            std::cerr << "Error: Failed to open prompt ini path: " << config.promptIniPath << std::endl;
            return 1;
        }

        std::cout << "Starting VLM Test..." << std::endl;
        std::cout << "Vision Model: " << config.visionModelPath << std::endl;
        std::cout << "Image: " << (config.imagePath.empty() ? "(random 640x640)" : config.imagePath) << std::endl;
        std::cout << "Prompt INI: " << config.promptIniPath << std::endl;
        std::cout << "Vision Core Mask: 0x" << std::hex << config.visionCoreMask
                  << ", LLM Core Mask: 0x" << config.llmCoreMask << std::dec << std::endl;
        status = service->runVlmTest(config,
                                     visionModelFd,
                                     visionWeightFd,
                                     llmModelFd,
                                     llmWeightFd,
                                     tokenizerFd,
                                     embeddingFd,
                                     imageFd,
                                     promptIniFd,
                                     callback);

    } else if (command == "cnn") {
        CnnConfig config;
        // Defaults
        config.cntLoop = 1;
        config.deviceId = 0;
        config.coreMask = 0;
        config.timeLoop = 0.0f;
        config.yuvInput = false;

        struct option long_options[] = {
            {"model", required_argument, 0, 'm'},
            {"weight", required_argument, 0, 'w'},
            {"image", required_argument, 0, 'i'},
            {"loop", required_argument, 0, 'l'},
            {"time", required_argument, 0, 'T'},
            {"time_loop", required_argument, 0, 'T'},
            {"core", required_argument, 0, 'c'},
            {"device", required_argument, 0, 'd'},
            {"yuv", no_argument, 0, 'y'},
            {0, 0, 0, 0}
        };

        int c;
        while ((c = getopt_long(argc, argv, "m:w:i:l:T:c:d:y", long_options, nullptr)) != -1) {
            switch (c) {
                case 'm': config.modelPath = optarg; break;
                case 'w': config.weightPath = optarg; break;
                case 'i': config.imagePath = optarg; break;
                case 'l': config.cntLoop = std::stoi(optarg); break;
                case 'T': config.timeLoop = std::stof(optarg); break;
                case 'c': config.coreMask = static_cast<int32_t>(std::stoul(optarg, nullptr, 0)); break;
                case 'd': config.deviceId = std::stoi(optarg); break;
                case 'y': config.yuvInput = true; break;
                default: printUsage(argv[0]); return 1;
            }
        }

        if (config.timeLoop > 0.0f) {
            config.cntLoop = 1;
        }

        if (config.modelPath.empty()) {
            std::cerr << "Error: CNN Model path is required (-m)" << std::endl;
            return 1;
        }
        if (config.weightPath.empty()) {
            std::cerr << "Error: Weight path is required (-w)" << std::endl;
            return 1;
        }

        ScopedFileDescriptor modelFd = openReadOnlyFd(config.modelPath, "CNN model");
        if (modelFd.get() < 0) {
            std::cerr << "Error: Failed to open model path: " << config.modelPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor weightFd = openReadOnlyFd(config.weightPath, "CNN weight");
        if (weightFd.get() < 0) {
            std::cerr << "Error: Failed to open weight path: " << config.weightPath << std::endl;
            return 1;
        }
        ScopedFileDescriptor imageFd;
        if (!config.imagePath.empty()) {
            imageFd = openReadOnlyFd(config.imagePath, "CNN image");
            if (imageFd.get() < 0) {
                std::cerr << "Error: Failed to open image path: " << config.imagePath << std::endl;
                return 1;
            }
        }

        std::cout << "Starting CNN Test..." << std::endl;
        std::cout << "Model: " << config.modelPath << std::endl;
        std::cout << "Image: " << (config.imagePath.empty() ? "(random 640x640)" : config.imagePath) << std::endl;
        std::cout << "Input: " << (config.yuvInput ? "YUV420SP_NV12" : "RGB888") << std::endl;
        std::cout << "Core Mask: 0x" << std::hex << config.coreMask << std::dec << std::endl;
        status = service->runCnnTest(config, modelFd, weightFd, imageFd, callback);

    } else {
        std::cerr << "Unknown command: " << command << std::endl;
        printUsage(argv[0]);
        return 1;
    }

    if (!status.isOk()) {
        ALOGE("Failed to call service method: %d", status.getServiceSpecificError());
        std::cerr << "Service call failed! Error: " << status.getServiceSpecificError() << std::endl;
        return 1;
    }

    // Wait for callback
    std::cout << "Waiting for result..." << std::endl;
    auto future = callback->mPromise.get_future();
    future.wait();
    
    std::cout << "Test completed." << std::endl;
    return 0;
}
