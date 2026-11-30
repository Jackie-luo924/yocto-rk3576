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
#include "RknnSmiClient.h"
#include <android-base/logging.h>
#include <log/log.h>
#include <iostream>

namespace aidl::rockchip::aidl::rknnsmi {


// ==================== AsyncCallbackHandler 实现 ====================

::ndk::ScopedAStatus AsyncCallbackHandler::onCallback(const RknnSmiResponse& response) {
    ALOGD("DEBUG: Received register callback: status=%d, intValue=%d, strData=%s", 
          response.status, response.intValue, response.strData.c_str());
    if (mOnRegisterCallback) {
        mOnRegisterCallback(response);
    } else {
        ALOGW("WARN: mOnRegisterCallback is null, no callback to invoke");
    }
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus AsyncCallbackHandler::onAsyncComplete(int64_t requestId, const RknnSmiResponse& response) {
    ALOGD("DEBUG: Async request %lld completed", (long long)requestId);
    if (mOnComplete) {
        mOnComplete(requestId, response);
    }
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus AsyncCallbackHandler::onAsyncError(int64_t requestId, int32_t errorCode, const std::string& errorMessage) {
    ALOGE("ERR: Async request %lld failed with error %d: %s", (long long)requestId, errorCode, errorMessage.c_str());
    if (mOnError) {
        mOnError(requestId, errorCode, errorMessage);
    }
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus AsyncCallbackHandler::onAsyncProgress(int64_t requestId, int32_t progress) {
    ALOGD("DEBUG: Async request %lld progress: %d%%", (long long)requestId, progress);
    if (mOnProgress) {
        mOnProgress(requestId, progress);
    }
    return ::ndk::ScopedAStatus::ok();
}

// ==================== AsyncRknnSmiClient 实现 ====================

AsyncRknnSmiClient::AsyncRknnSmiClient() : mConnected(false), mAutoUnregisterRunning(false) {
    ALOGD("DEBUG: AsyncRknnSmiClient created");
    // 创建持久的callback handler
    mCallbackHandler = ndk::SharedRefBase::make<AsyncCallbackHandler>();
}

AsyncRknnSmiClient::~AsyncRknnSmiClient() {
    ALOGD("DEBUG: AsyncRknnSmiClient destructor started");
    
    // 停止自动注销线程
    mAutoUnregisterRunning = false;
    if (mAutoUnregisterThread.joinable()) {
        mAutoUnregisterThread.join();
        ALOGD("DEBUG: Auto-unregister thread joined");
    }
    
    // 注销所有注册的任务（检查服务连接状态）
    if (mConnected && mService != nullptr) {
        //unregisterAllTasks();
        ALOGD("DEBUG: All tasks unregistered in destructor");
    } else {
        ALOGD("DEBUG: Service not connected, skipping task unregistration");
    }
    
    // 断开连接（检查连接状态）
    if (mConnected && mService != nullptr) {
        disconnect();
        ALOGD("DEBUG: Service disconnected in destructor");
    } else {
        ALOGD("DEBUG: Service already disconnected");
    }
    
    // 清理callback handler
    if (mCallbackHandler) {
        mCallbackHandler.reset();
        ALOGD("DEBUG: Callback handler reset");
    }
    
    ALOGD("DEBUG: AsyncRknnSmiClient destructor completed");
}

bool AsyncRknnSmiClient::connect() {
    std::lock_guard<std::mutex> lock(mMutex);
    
    if (mConnected) {
        ALOGD("DEBUG: Already connected to RknnSmi service");
        return true;
    }

    const std::string serviceName = "rockchip.aidl.rknnsmi.IRknnSmi/default";
    
    // 获取服务
    ndk::SpAIBinder binder = ndk::SpAIBinder(AServiceManager_waitForService(serviceName.c_str()));
    if (binder == nullptr) {
        ALOGE("ERR: Failed to get RknnSmi service: %s", serviceName.c_str());
        return false;
    }

    mService = IRknnSmi::fromBinder(binder);
    if (mService == nullptr) {
        ALOGE("ERR: Failed to create IRknnSmi interface");
        return false;
    }

    mConnected = true;
    ALOGD("DEBUG: Connected to RknnSmi service successfully");
    return true;
}

void AsyncRknnSmiClient::disconnect() {
    std::lock_guard<std::mutex> lock(mMutex);
    
    if (mConnected && mService != nullptr) {
        ALOGD("DEBUG: Disconnecting from RknnSmi service");
    }
    
    mService = nullptr;
    mConnected = false;
    ALOGD("DEBUG: Disconnected from RknnSmi service");
}

// 单次执行接口实现
bool AsyncRknnSmiClient::runOnce(const RknnSmiRequest& request,
                                 AsyncCallbackHandler::RegisterCallback onCallback) {
    std::lock_guard<std::mutex> lock(mMutex);
    
    if (!mConnected || mService == nullptr) {
        ALOGE("ERR: Service not connected");
        return false;
    }
    
    auto onceCallback = ndk::SharedRefBase::make<AsyncCallbackHandler>();
    if (onCallback) {
        onceCallback->setRegisterCallback(onCallback);
    } else {
        ALOGW("WARN: onCallback is null, no callback will be set");
    }
    
    // 调用服务的runOnce接口
    mService->runOnce(request, onceCallback);
    
    ALOGD("DEBUG: runOnce executed successfully");
    return true;
}

// Register/Unregister接口实现
int32_t AsyncRknnSmiClient::registerTask(const RknnSmiRequest& request, 
                                        AsyncCallbackHandler::RegisterCallback onCallback,
                                        int32_t intervalSeconds) {
    std::lock_guard<std::mutex> lock(mMutex);
    
    if (!mConnected || mService == nullptr) {
        ALOGE("ERR: Service not connected");
        return -1;
    }

    // 创建专用的callback handler用于register
    auto registerCallback = ndk::SharedRefBase::make<AsyncCallbackHandler>();
    if (onCallback) {
        registerCallback->setRegisterCallback(onCallback);
    }
    
    mService->registerTask(request, registerCallback, intervalSeconds);
#if 0
    // 保存到本地任务列表
    {
        std::lock_guard<std::mutex> regLock(mRegisterMutex);
        RegisteredTask task;
        task.registrationId = registrationId;
        task.request = request;
        task.callback = registerCallback;
        task.registeredTime = std::chrono::steady_clock::now();
        mRegisteredTasks[registrationId] = task;
        
        ALOGD("DEBUG: Registered task %d with interval %d seconds", registrationId, intervalSeconds);
    }
#endif
    return 0;
}

bool AsyncRknnSmiClient::unregisterTask(int32_t registrationId) {
    std::lock_guard<std::mutex> lock(mMutex);
    
    if (!mConnected || mService == nullptr) {
        ALOGE("ERR: Service not connected");
        return false;
    }
    
    mService->unregisterTask(registrationId);
#if 0
    // 从本地任务列表中移除
    {
        std::lock_guard<std::mutex> regLock(mRegisterMutex);
        auto it = mRegisteredTasks.find(registrationId);
        if (it != mRegisteredTasks.end()) {
            mRegisteredTasks.erase(it);
            ALOGD("DEBUG: Unregistered task %d", registrationId);
        }
    }
#endif
    return true;
}
#if 0
void AsyncRknnSmiClient::unregisterAllTasks() {
    std::vector<int32_t> taskIds;
    
    // 收集所有任务ID
    {
        std::lock_guard<std::mutex> regLock(mRegisterMutex);
        ALOGD("DEBUG: Unregistering all %zu registered tasks", mRegisteredTasks.size());
        
        for (const auto& pair : mRegisteredTasks) {
            taskIds.push_back(pair.first);
        }
    }
    
    // 释放锁后逐个注销，避免死锁
    for (int32_t taskId : taskIds) {
        if (!unregisterTask(taskId)) {
            ALOGE("ERR: Failed to unregister task %d", taskId);
        }
    }
    
    ALOGD("DEBUG: All tasks unregistered");
}
#endif
}  // namespace aidl::rockchip::aidl::rknnsmi
