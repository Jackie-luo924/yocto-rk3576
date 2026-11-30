/*
 * Copyright 2025 Rockchip Electronics Co. LTD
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
#pragma once

#include <aidl/rockchip/aidl/rknnsmi/IRknnSmi.h>
#include <aidl/rockchip/aidl/rknnsmi/BnRknnSmiCallback.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <stdlib.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <future>
#include <functional>
#include <atomic>
#include <unordered_map>
#include <thread>

using ::aidl::rockchip::aidl::rknnsmi::IRknnSmi;
using ::aidl::rockchip::aidl::rknnsmi::RknnSmiCmd;
using ::aidl::rockchip::aidl::rknnsmi::RknnSmiRequest;
using ::aidl::rockchip::aidl::rknnsmi::RknnSmiResponse;
using ::aidl::rockchip::aidl::rknnsmi::IRknnSmiCallback;
using ::aidl::rockchip::aidl::rknnsmi::BnRknnSmiCallback;

using ::ndk::SpAIBinder;
using namespace std;

using ndk::SharedRefBase;
using ndk::ScopedAStatus;

namespace aidl::rockchip::aidl::rknnsmi {

struct DeviceInfo {
    int deviceId;
    std::string name;
    std::string description;
};

struct ChipInfo {
    int chipId;
    std::string name;
    std::string version;
};

struct CpuInfo {
    int frequency;      // MHz
    int utilization;    // Percentage
    std::string description;
};

struct NpuInfo {
    int frequency;      // MHz
    int utilization;    // Percentage
    std::string description;
};

struct MemoryInfo {
    int totalSize;      // MB
    int freeSize;       // MB
    std::string description;
};

// 异步回调处理器
class AsyncCallbackHandler : public BnRknnSmiCallback {
public:
    using CompletionCallback = std::function<void(int64_t requestId, const RknnSmiResponse& response)>;
    using ErrorCallback = std::function<void(int64_t requestId, int errorCode, const std::string& errorMessage)>;
    using ProgressCallback = std::function<void(int64_t requestId, int progress)>;
    using RegisterCallback = std::function<void(const RknnSmiResponse& response)>;

    AsyncCallbackHandler(CompletionCallback onComplete = nullptr,
                        ErrorCallback onError = nullptr,
                        ProgressCallback onProgress = nullptr,
                        RegisterCallback onRegisterCallback = nullptr)
        : mOnComplete(onComplete), mOnError(onError), mOnProgress(onProgress), mOnRegisterCallback(onRegisterCallback) {}
    
    // 设置回调函数
    void setCallbacks(CompletionCallback onComplete, ErrorCallback onError, ProgressCallback onProgress) {
        mOnComplete = onComplete;
        mOnError = onError;
        mOnProgress = onProgress;
    }
    
    // 设置register回调函数
    void setRegisterCallback(RegisterCallback onRegisterCallback) {
        mOnRegisterCallback = onRegisterCallback;
    }

    // 实现IRknnSmiCallback接口
    ::ndk::ScopedAStatus onCallback(const RknnSmiResponse& response) override;
    ::ndk::ScopedAStatus onAsyncComplete(int64_t requestId, const RknnSmiResponse& response) override;
    ::ndk::ScopedAStatus onAsyncError(int64_t requestId, int32_t errorCode, const std::string& errorMessage) override;
    ::ndk::ScopedAStatus onAsyncProgress(int64_t requestId, int32_t progress) override;

private:
    CompletionCallback mOnComplete;
    ErrorCallback mOnError;
    ProgressCallback mOnProgress;
    RegisterCallback mOnRegisterCallback;
};

// RKNN-SMI 客户端包装器（支持同步、异步、注册任务等完整功能）
class AsyncRknnSmiClient {
public:
    AsyncRknnSmiClient();
    ~AsyncRknnSmiClient();

    // 连接到服务
    bool connect();
    void disconnect();

    // 同步接口（兼容原有代码）
    bool runSync(const RknnSmiRequest& request, RknnSmiResponse& response);
    
    // 单次执行接口
    bool runOnce(const RknnSmiRequest& request,
                 AsyncCallbackHandler::RegisterCallback onCallback = nullptr);
    
    // Register/Unregister 接口
    int32_t registerTask(const RknnSmiRequest& request, 
                        AsyncCallbackHandler::RegisterCallback onCallback = nullptr,
                        int32_t intervalSeconds = 5);
    bool unregisterTask(int32_t registrationId);
    
    // 自动管理：运行指定时间后自动unregister所有任务
    void runWithAutoUnregister(int32_t durationSeconds = 10);
    void unregisterAllTasks();

private:
    struct RegisteredTask {
        int32_t registrationId;
        RknnSmiRequest request;
        std::shared_ptr<AsyncCallbackHandler> callback;
        std::chrono::steady_clock::time_point registeredTime;
    };

    std::shared_ptr<IRknnSmi> mService;
    std::shared_ptr<AsyncCallbackHandler> mCallbackHandler;  // 持久的callback handler
    std::mutex mMutex;
    bool mConnected;
    
    // Register任务管理
    std::unordered_map<int32_t, RegisteredTask> mRegisteredTasks;
    std::mutex mRegisterMutex;
    std::atomic<bool> mAutoUnregisterRunning;
    std::thread mAutoUnregisterThread;
};

}  // namespace aidl::rockchip::aidl::rknnsmi




