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

#include <aidl/rockchip/aidl/rknnsmi/BnRknnSmi.h>
#include <aidl/rockchip/aidl/rknnsmi/IRknnSmiCallback.h>
#include <mutex>
#include <vector>
#include <thread>
#include <queue>
#include <atomic>
#include <future>
#include <unordered_map>
#include <chrono>
#include <algorithm>
#include <android/binder_auto_utils.h>

namespace aidl {
namespace rockchip {
namespace aidl {
namespace rknnsmi {
namespace impl {


struct TimedTask {
    int registrationId;
    RknnSmiRequest request;
    std::shared_ptr<IRknnSmiCallback> callback;
    int intervalSeconds;
    std::chrono::steady_clock::time_point nextExecution;
    bool active;
    void* clientToken;  // Used to identify the unique token of the client
    
    TimedTask() : registrationId(-1), intervalSeconds(5), active(false), clientToken(nullptr) {}
    
    // Used to sort the priority queue, the earlier the time, the higher the priority
    bool operator>(const TimedTask& other) const {
        return nextExecution > other.nextExecution;
    }
};

class RknnSmi : public BnRknnSmi {
public:
    RknnSmi();
    virtual ~RknnSmi();

    // Single execution interface (oneway)
    ::ndk::ScopedAStatus runOnce(const RknnSmiRequest& request, const std::shared_ptr<IRknnSmiCallback>& callback) override;
    
    // Timed task interface (oneway)
    ::ndk::ScopedAStatus registerTask(const RknnSmiRequest& request, const std::shared_ptr<IRknnSmiCallback>& callback, int32_t intervalSeconds) override;
    ::ndk::ScopedAStatus unregisterTask(int32_t registrationId) override;
    
    // Service lifecycle management
    void requestShutdown();
    void setIdleShutdownEnabled(bool enabled);
    bool isShutdownRequested() const { return mShutdown; }

private:
    ::ndk::ScopedAStatus run(const RknnSmiRequest& request, RknnSmiResponse* response);
    
    // Helper methods
    ::ndk::ScopedAStatus handleGetDeviceList(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetDeviceInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetChipInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetCpuInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetNpuInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetMemoryInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetChipTemperature(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetDeviceTemperature(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetDevicePower(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetDeviceVoltage(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetChipHealth(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetSystemTime(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetFanInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetChipList(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetPcieInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetPcieErrEventCount(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetResetReason(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetWorkMode(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleSetCpuFreq(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleSetNpuFreq(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleSetWorkMode(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleSetLogLevel(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleResetDevice(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleHwResetDevice(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetVersion(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleCollectLog(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleRepeatInfo(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleGetPrefillMode(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleSetPrefillMode(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleSuspendDevice(const RknnSmiRequest& request, RknnSmiResponse* response);
    ::ndk::ScopedAStatus handleWakeupDevice(const RknnSmiRequest& request, RknnSmiResponse* response);

    // Async processing method
    void asyncWorkerThread();
    
    // Timed task processing method
    void processTimedTasks();
    int32_t generateRegistrationId();
    void scheduleNextExecution(TimedTask& task);
    
    // Client connection and idle management
    bool shouldShutdownDueToIdle();
    
    // Client connection management
    void* getClientToken(const std::shared_ptr<IRknnSmiCallback>& callback);
    void cleanupClientTasks(void* clientToken);
    bool isClientConnected(void* clientToken);
    static void onClientDied(void* cookie);
    static RknnSmi* getInstance() { return sInstance; }
    
    // Member variables
    bool mInitialized;
    
    // Client connection tracking
    struct ClientInfo {
        std::shared_ptr<IRknnSmiCallback> callback;
        ::ndk::ScopedAIBinder_DeathRecipient deathRecipient;
        std::vector<int32_t> taskIds;
        bool isAlive;
        
        ClientInfo() : isAlive(true) {}
    };
    std::unordered_map<void*, ClientInfo> mClients;
    std::mutex mClientMutex;
    std::chrono::steady_clock::time_point mLastClientActivity;
    std::atomic<bool> mIdleShutdownEnabled;
    
    // Static instance (for death notification callback)
    static RknnSmi* sInstance;
    
    // Synchronized execution lock - ensure cmd is not called simultaneously
    std::mutex mRunMutex;
    
    // Async processing related
    std::thread mAsyncWorker;
    std::atomic<bool> mShutdown;
    
    // Timed task related
    std::atomic<int32_t> mNextRegistrationId;
    std::priority_queue<TimedTask, std::vector<TimedTask>, std::greater<TimedTask>> mTimedTaskQueue;
    std::mutex mTimedTaskMutex;
    std::condition_variable mTimedTaskCondition;
    std::unordered_map<int32_t, TimedTask> mRegisteredTasks;
    std::mutex mRegisteredTasksMutex;
};

}  // namespace impl
}  // namespace rknnsmi
}  // namespace aidl
}  // namespace rockchip
}  // namespace aidl


