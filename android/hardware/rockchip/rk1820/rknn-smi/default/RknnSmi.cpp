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
#include "RknnSmi.h"

#include <log/log.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstring>
#include <iostream>
#include <chrono>
#include <condition_variable>
#include <cstdlib>

#include <rknnsmi.h>

namespace aidl {
namespace rockchip {
namespace aidl {
namespace rknnsmi {
namespace impl {

RknnSmi* RknnSmi::sInstance = nullptr;

RknnSmi::RknnSmi() : mInitialized(false), mIdleShutdownEnabled(true), 
                     mShutdown(false), mNextRegistrationId(1) {
    ALOGI("RknnSmi AIDL service created");
    mLastClientActivity = std::chrono::steady_clock::now();
    
    sInstance = this;
    
    ALOGD("Auto-initializing RKNN-SMI on service startup");
    int ret = rknnsmi_init();
    if (ret == RKNNSMI_SUCCESS) {
        mInitialized = true;
        ALOGI("RKNN-SMI auto-initialized successfully");
    } else {
        mInitialized = false;
        ALOGE("Failed to auto-initialize RKNN-SMI: %d", ret);
    }
    
    mAsyncWorker = std::thread(&RknnSmi::asyncWorkerThread, this);
    ALOGD("DEBUG: Async worker thread started in constructor");
}

RknnSmi::~RknnSmi() {
    ALOGI("RknnSmi AIDL service destroyed");
    
    sInstance = nullptr;
    
    mShutdown = true;
    mTimedTaskCondition.notify_all();
    if (mAsyncWorker.joinable()) {
        mAsyncWorker.join();
        ALOGD("DEBUG: Async worker thread joined in destructor");
    }
    
    if (mInitialized) {
        ALOGD("Auto-deinitializing RKNN-SMI on service shutdown");
        int ret = rknnsmi_deinit();
        if (ret == RKNNSMI_SUCCESS) {
            ALOGI("RKNN-SMI auto-deinitialized successfully");
        } else {
            ALOGE("Failed to auto-deinitialize RKNN-SMI: %d", ret);
        }
        mInitialized = false;
    }
}

::ndk::ScopedAStatus RknnSmi::run(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("RknnSmi::run cmd: %d, deviceId: %d, chipId: %d", 
          static_cast<int>(request.cmd), request.deviceId, request.chipId);
    
    if (response == nullptr) {
        ALOGE("Response pointer is null");
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }

    // Update client activity time
    {
        std::lock_guard<std::mutex> clientLock(mClientMutex);
        mLastClientActivity = std::chrono::steady_clock::now();
    }
    
    // Use mutex to ensure cmd is not called simultaneously
    std::lock_guard<std::mutex> lock(mRunMutex);
    ALOGD("DEBUG: Acquired run mutex for cmd: %d", static_cast<int>(request.cmd));

    response->cmd = request.cmd;
    response->deviceId = request.deviceId;
    response->chipId = request.chipId;
    // Initialize response completely for out paramete
    switch (request.cmd) {
        case RknnSmiCmd::CMD_GET_DEVICE_LIST:
            return handleGetDeviceList(request, response);
        case RknnSmiCmd::CMD_GET_DEVICE_INFO:
            return handleGetDeviceInfo(request, response);
        case RknnSmiCmd::CMD_GET_CHIP_INFO:
            return handleGetChipInfo(request, response);
        case RknnSmiCmd::CMD_GET_CHIP_LIST:
            return handleGetChipList(request, response);
        case RknnSmiCmd::CMD_GET_CPU_INFO:
            return handleGetCpuInfo(request, response);
        case RknnSmiCmd::CMD_GET_NPU_INFO:
            return handleGetNpuInfo(request, response);
        case RknnSmiCmd::CMD_GET_MEMORY_INFO:
            return handleGetMemoryInfo(request, response);
        case RknnSmiCmd::CMD_GET_CHIP_TEMPERATURE:
            return handleGetChipTemperature(request, response);
        case RknnSmiCmd::CMD_GET_DEVICE_TEMPERATURE:
            return handleGetDeviceTemperature(request, response);
        case RknnSmiCmd::CMD_GET_DEVICE_POWER:
            return handleGetDevicePower(request, response);
        case RknnSmiCmd::CMD_GET_DEVICE_VOLTAGE:
            return handleGetDeviceVoltage(request, response);
        case RknnSmiCmd::CMD_GET_CHIP_HEALTH:
            return handleGetChipHealth(request, response);
        case RknnSmiCmd::CMD_GET_SYSTEM_TIME:
            return handleGetSystemTime(request, response);
        case RknnSmiCmd::CMD_GET_FAN_INFO:
            return handleGetFanInfo(request, response);
        case RknnSmiCmd::CMD_GET_PCIE_INFO:
            return handleGetPcieInfo(request, response);
        case RknnSmiCmd::CMD_GET_PCIE_ERR_EVENT_COUNT:
            return handleGetPcieErrEventCount(request, response);
        case RknnSmiCmd::CMD_GET_RESET_REASON:
            return handleGetResetReason(request, response);
        case RknnSmiCmd::CMD_GET_WORK_MODE:
            return handleGetWorkMode(request, response);
        case RknnSmiCmd::CMD_SET_CPU_FREQ:
            return handleSetCpuFreq(request, response);
        case RknnSmiCmd::CMD_SET_NPU_FREQ:
            return handleSetNpuFreq(request, response);
        case RknnSmiCmd::CMD_SET_WORK_MODE:
            return handleSetWorkMode(request, response);
        case RknnSmiCmd::CMD_SET_LOG_LEVEL:
            return handleSetLogLevel(request, response);
        case RknnSmiCmd::CMD_RESET_DEVICE:
            return handleResetDevice(request, response);
        case RknnSmiCmd::CMD_HW_RESET_DEVICE:
            return handleHwResetDevice(request, response);
        case RknnSmiCmd::CMD_GET_VERSION:
            return handleGetVersion(request, response);
        case RknnSmiCmd::CMD_COLLECT_LOG:
            return handleCollectLog(request, response);
        case RknnSmiCmd::CMD_REPEAT_INFO:
            return handleRepeatInfo(request, response);
        case RknnSmiCmd::CMD_GET_PREFILL_MODE:
            return handleGetPrefillMode(request, response);
        case RknnSmiCmd::CMD_SET_PREFILL_MODE:
            return handleSetPrefillMode(request, response);
        case RknnSmiCmd::CMD_SUSPEND_DEVICE:
            return handleSuspendDevice(request, response);
        case RknnSmiCmd::CMD_WAKEUP_DEVICE:
            return handleWakeupDevice(request, response);
        default:
            ALOGE("Unknown command: %d", static_cast<int>(request.cmd));
            return ::ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }
}

::ndk::ScopedAStatus RknnSmi::runOnce(const RknnSmiRequest& request, const std::shared_ptr<IRknnSmiCallback>& callback) {
    ALOGD("RknnSmi::runOnce cmd: %d, deviceId: %d, chipId: %d", 
          static_cast<int>(request.cmd), request.deviceId, request.chipId);
    
    if (callback == nullptr) {
        ALOGE("Callback is null");
        return ::ndk::ScopedAStatus::fromServiceSpecificError(-1);
    }
    
    RknnSmiResponse response;
    ::ndk::ScopedAStatus status = run(request, &response);
    
    if (status.isOk()) {
        callback->onCallback(response);
        ALOGD("DEBUG: runOnce executed successfully and callback invoked");
    } else {
        callback->onAsyncError(0, status.getServiceSpecificError(), status.getMessage());
        ALOGE("ERR: runOnce failed: %s", status.getMessage());
    }
    
    return ::ndk::ScopedAStatus::ok();
}

void RknnSmi::asyncWorkerThread() {
    ALOGD("Async worker thread started");
    
    while (!mShutdown) {
        bool hasTimedTask = false;
        
        {
            std::unique_lock<std::mutex> lock(mTimedTaskMutex);
            if (!mTimedTaskQueue.empty()) {
                auto now = std::chrono::steady_clock::now();
                const TimedTask& topTask = mTimedTaskQueue.top();
                if (topTask.nextExecution <= now) {
                    hasTimedTask = true;
                }
            }
        }
        
        if (hasTimedTask) {
            processTimedTasks();
        }
        
        if (!hasTimedTask) {
            if (mIdleShutdownEnabled && shouldShutdownDueToIdle()) {
                ALOGI("Shutting down service due to idle timeout");
                requestShutdown();
                break;
            }
            
            std::chrono::milliseconds waitTime(100); // Default 100ms timeout
            {
                std::unique_lock<std::mutex> lock(mTimedTaskMutex);
                if (!mTimedTaskQueue.empty()) {
                    auto now = std::chrono::steady_clock::now();
                    const TimedTask& topTask = mTimedTaskQueue.top();
                    if (topTask.nextExecution > now) {
                        auto taskWaitTime = topTask.nextExecution - now;
                        waitTime = std::chrono::duration_cast<std::chrono::milliseconds>(taskWaitTime);
                        if (waitTime > std::chrono::milliseconds(5000)) {
                            waitTime = std::chrono::milliseconds(5000);
                        }
                    }
                }
            }
            
            std::unique_lock<std::mutex> lock(mTimedTaskMutex);
            mTimedTaskCondition.wait_for(lock, waitTime, [this] {
                return !mTimedTaskQueue.empty() || mShutdown;
            });
        }
    }
    
    ALOGD("Async worker thread stopped");
}


bool RknnSmi::shouldShutdownDueToIdle() {
    std::lock_guard<std::mutex> lock(mClientMutex);
    
    {
        std::lock_guard<std::mutex> taskLock(mRegisteredTasksMutex);
        if (!mRegisteredTasks.empty()) {
            return false;
        }
    }
    
    auto now = std::chrono::steady_clock::now();
    auto idleTime = std::chrono::duration_cast<std::chrono::seconds>(now - mLastClientActivity);
    
    const int IDLE_TIMEOUT_SECONDS = 30;
    bool shouldShutdown = idleTime.count() > IDLE_TIMEOUT_SECONDS;
    
    if (shouldShutdown) {
        ALOGI("Service idle for %lld seconds, initiating shutdown", (long long)idleTime.count());
        exit(0);
    }
    
    return shouldShutdown;
}

void RknnSmi::setIdleShutdownEnabled(bool enabled) {
    mIdleShutdownEnabled = enabled;
    ALOGD("DEBUG: Idle shutdown %s", enabled ? "enabled" : "disabled");
}

void* RknnSmi::getClientToken(const std::shared_ptr<IRknnSmiCallback>& callback) {
    if (!callback) {
        return nullptr;
    }
    
    std::lock_guard<std::mutex> lock(mClientMutex);
    
    void* token = callback.get();
    
    auto it = mClients.find(token);
    if (it != mClients.end()) {
        return token;  // Already exists, return directly
    }
    
    // Create new client information
    ClientInfo clientInfo;
    clientInfo.callback = callback;
    clientInfo.isAlive = true;
    
    // Set death notification
    clientInfo.deathRecipient = ::ndk::ScopedAIBinder_DeathRecipient(
        AIBinder_DeathRecipient_new(onClientDied));
    
    if (clientInfo.deathRecipient.get()) {
        AIBinder* binder = callback->asBinder().get();
        if (binder) {
            binder_status_t status = AIBinder_linkToDeath(binder, 
                                                        clientInfo.deathRecipient.get(), 
                                                        token);
            if (status != STATUS_OK) {
                ALOGE("Failed to link to death for client %p: %d", token, status);
            }
        }
    }
    
    mClients[token] = std::move(clientInfo);
    ALOGD("DEBUG: Registered client %p", token);
    
    return token;
}

void RknnSmi::cleanupClientTasks(void* clientToken) {
    if (!clientToken) {
        return;
    }
    
    std::lock_guard<std::mutex> lock(mClientMutex);
    auto it = mClients.find(clientToken);
    if (it == mClients.end()) {
        return;
    }
    
    // Mark client as disconnected
    it->second.isAlive = false;
    
    // Clean up all timed tasks for this client
    {
        std::lock_guard<std::mutex> taskLock(mRegisteredTasksMutex);
        for (int32_t taskId : it->second.taskIds) {
            auto taskIt = mRegisteredTasks.find(taskId);
            if (taskIt != mRegisteredTasks.end()) {
                taskIt->second.active = false;
                mRegisteredTasks.erase(taskIt);
                ALOGD("DEBUG: Cleaned up task %d for disconnected client %p", taskId, clientToken);
            }
        }
    }
    
    // Remove client information
    mClients.erase(it);
    ALOGD("DEBUG: Cleaned up client %p", clientToken);
}

bool RknnSmi::isClientConnected(void* clientToken) {
    if (!clientToken) {
        return false;
    }
    
    std::lock_guard<std::mutex> lock(mClientMutex);
    auto it = mClients.find(clientToken);
    return it != mClients.end() && it->second.isAlive;
}

void RknnSmi::onClientDied(void* cookie) {
    ALOGD("DEBUG: Client %p died", cookie);
    
    if (sInstance) {
        sInstance->cleanupClientTasks(cookie);
    }
}

void RknnSmi::requestShutdown() {
    ALOGI("Service shutdown requested");
    mShutdown = true;
    mTimedTaskCondition.notify_all();
}



::ndk::ScopedAStatus RknnSmi::handleGetDeviceList(const RknnSmiRequest& request, RknnSmiResponse* response) {
    (void)request;  // Unused parameter
    ALOGD("Getting device list");
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct nsmi_device_list device_list;
    int ret = rknnsmi_get_device_list(&device_list);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = device_list.count;
        
        // Build complete device list information (consistent with CLI tool info -l output)
        std::string deviceStr = "DeviceCount:" + std::to_string(device_list.count);
        
        for (int i = 0; i < device_list.count && i < MAX_DEVICE_CNT; i++) {
            deviceStr += " Device_ID:" + std::to_string(device_list.dev[i].global_id);
            
            // Get communication mode
            static const char* comm_mode_str[] = {"PCIe", "USB", "UNKNOWN"};
            const char* comm_mode = (device_list.dev[i].mode < 3) ? comm_mode_str[device_list.dev[i].mode] : "UNKNOWN";
            deviceStr += " CommMode:" + std::string(comm_mode);
            
            // Get device information (product name and serial number)
            struct nsmi_device_info device_info;
            if (rknnsmi_get_device_info(device_list.dev[i].global_id, &device_info) == RKNNSMI_SUCCESS) {
                deviceStr += " Product:" + std::string(device_info.product_name);
                deviceStr += " Serial:" + std::string(device_info.serial_num);
            } else {
                deviceStr += " Product:NA Serial:NA";
            }
            
            // Get chip list
            uint16_t chip_list[MAX_CHIP_CNT] = {0};
            uint16_t chip_count = 0;
            if (rknnsmi_get_chip_list(device_list.dev[i].global_id, &chip_count, chip_list, sizeof(chip_list)) == RKNNSMI_SUCCESS) {
                deviceStr += " ChipCount:" + std::to_string(chip_count);
                
                for (int j = 0; j < chip_count && j < MAX_CHIP_CNT; j++) {
                    deviceStr += " Chip_ID:" + std::to_string(chip_list[j]);
                    
                    // Get chip name
                    struct nsmi_chip_info chip_info;
                    if (rknnsmi_get_chip_info(device_list.dev[i].global_id, chip_list[j], &chip_info) == RKNNSMI_SUCCESS) {
                        deviceStr += " Chip_Name:" + std::string(chip_info.chip_name);
                    } else {
                        deviceStr += " Chip_Name:NA";
                    }
                }
            } else {
                deviceStr += " ChipCount:0";
            }
        }
        
        response->strData = deviceStr;
        ALOGD("Found %d devices with complete info", device_list.count);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get device list";
        ALOGE("Failed to get device list: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetDeviceInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting device info for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct nsmi_device_info device_info;
    int ret = rknnsmi_get_device_info(request.deviceId, &device_info);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        
        // Build string containing complete device information (consistent with CLI tool)
        char infoStr[512];
        snprintf(infoStr, sizeof(infoStr), 
                "Product:%s Manufacturer:%s Serial:%s",
                device_info.product_name, 
                device_info.manufacturer, 
                device_info.serial_num);
        response->strData = infoStr;
        
        ALOGD("Device info: Product=%s, Manufacturer=%s, Serial=%s", 
              device_info.product_name, device_info.manufacturer, device_info.serial_num);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get device info";
        ALOGE("Failed to get device info: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetChipInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting chip info for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct nsmi_chip_info chip_info;
    int ret = rknnsmi_get_chip_info(request.deviceId, request.chipId, &chip_info);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Chip info retrieved successfully";
        
        // Serialize chip information to strData
        char infoStr[512];
        char cpuid_str[64] = {0};
        
        // Convert CPUID binary data to hex string
        for (int i = 0; i < chip_info.cpuid_len && i < 16; i++) {
            snprintf(cpuid_str + i * 2, sizeof(cpuid_str) - i * 2, "%02X", chip_info.cpuid[i]);
        }
        
        snprintf(infoStr, sizeof(infoStr), 
                "ChipID:%d Name:%s Version:%s CPUID:%s CPUCount:%d NPUCount:%d",
                chip_info.chip_id, chip_info.chip_name, chip_info.chip_ver,
                cpuid_str, chip_info.cpu_cnt, chip_info.npu_cnt);
        response->strData = infoStr;
        
        ALOGD("Chip info: ID=%d, Name=%s, Version=%s, CPUCount=%d, NPUCount=%d", 
              chip_info.chip_id, chip_info.chip_name, chip_info.chip_ver, 
              chip_info.cpu_cnt, chip_info.npu_cnt);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get chip info";
        ALOGE("Failed to get chip info: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetCpuInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting CPU info for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct nsmi_cpu_info cpu_info;
    int ret = rknnsmi_get_cpu_info(request.deviceId, request.chipId, &cpu_info);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = cpu_info.cur_freq; // Current CPU frequency in MHz
        
        // Build string containing all information
        std::string infoStr = "Current:" + std::to_string(cpu_info.cur_freq) + 
                             "MHz Cores:" + std::to_string(cpu_info.core_cnt) + 
                             " Util:" + std::to_string(cpu_info.util_rate) + "%";
        
        // Add supported frequency list
        if (cpu_info.support_freq_cnt > 0) {
            infoStr += " Available:";
            for (int i = 0; i < cpu_info.support_freq_cnt && i < MAX_FREQ_CNT; i++) {
                if (i > 0) infoStr += " ";
                infoStr += std::to_string(cpu_info.support_freq_list[i]);
            }
        }
        
        response->strData = infoStr;
        ALOGD("CPU info: %d MHz, %d cores, %d%% util, %d supported freqs", 
              cpu_info.cur_freq, cpu_info.core_cnt, cpu_info.util_rate, cpu_info.support_freq_cnt);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get CPU info";
        ALOGE("Failed to get CPU info: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetNpuInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting NPU info for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct nsmi_npu_info npu_info;
    int ret = rknnsmi_get_npu_info(request.deviceId, request.chipId, &npu_info);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = npu_info.cur_freq; // Current NPU frequency in MHz
        
        // Build string containing all information
        std::string infoStr = "Current:" + std::to_string(npu_info.cur_freq) + 
                             "MHz Cores:" + std::to_string(npu_info.core_cnt) + 
                             " Util:" + std::to_string(npu_info.util_rate) + "%";
        
        // Add supported frequency list
        if (npu_info.support_freq_cnt > 0) {
            infoStr += " Available:";
            for (int i = 0; i < npu_info.support_freq_cnt && i < MAX_FREQ_CNT; i++) {
                if (i > 0) infoStr += " ";
                infoStr += std::to_string(npu_info.support_freq_list[i]);
            }
        }
        
        response->strData = infoStr;
        ALOGD("NPU info: %d MHz, %d cores, %d%% util, %d supported freqs", 
              npu_info.cur_freq, npu_info.core_cnt, npu_info.util_rate, npu_info.support_freq_cnt);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get NPU info";
        ALOGE("Failed to get NPU info: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetMemoryInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting memory info for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct nsmi_memory_info memory_info;
    int ret = rknnsmi_get_memory_info(request.deviceId, request.chipId, &memory_info);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Memory info retrieved successfully";
        
        // Serialize memory information to strData (consistent with CLI tool, using MB units)
        char infoStr[512];
        snprintf(infoStr, sizeof(infoStr), 
                "Total:%.2fMB Free:%.2fMB UtilRate:%d%% CurFreq:%dMHz",
                memory_info.total_size / (1024.0 * 1024.0),
                memory_info.free_size / (1024.0 * 1024.0),
                memory_info.util_rate, memory_info.cur_freq);
        response->strData = infoStr;
        
        ALOGD("Memory info: Total=%.2fGB, Free=%.2fGB, UtilRate=%d%%, CurFreq=%dMHz",
              memory_info.total_size / (1024.0 * 1024.0 * 1024.0),
              memory_info.free_size / (1024.0 * 1024.0 * 1024.0),
              memory_info.util_rate, memory_info.cur_freq);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get memory info";
        ALOGE("Failed to get memory info: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetChipTemperature(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting chip temperature for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    int32_t temperature;
    int ret = rknnsmi_get_chip_temperature(request.deviceId, request.chipId, &temperature);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = temperature; // Temperature in millidegrees Celsius
        ALOGD("Chip temperature: %d millidegrees (%.1f°C)", temperature, temperature / 1000.0);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        ALOGE("Failed to get chip temperature: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetDeviceTemperature(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting device temperature for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    int32_t temperature;
    int ret = rknnsmi_get_device_temperature(request.deviceId, &temperature);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = temperature; // Temperature in millidegrees Celsius
        ALOGD("Device temperature: %d millidegrees (%.1f°C)", temperature, temperature / 1000.0);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        ALOGE("Failed to get device temperature: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetDevicePower(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting device power for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    uint32_t power;
    int ret = rknnsmi_get_device_power(request.deviceId, &power);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = power; // Power in milliwatts
        ALOGD("Device power: %d milliwatts (%.1fW)", power, power / 1000.0);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        ALOGE("Failed to get device power: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleSetCpuFreq(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Setting CPU frequency for device %d, chip %d to %d MHz", request.deviceId, request.chipId, request.intValue);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    int ret = rknnsmi_set_cpu_freq(request.deviceId, request.chipId, request.intValue);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = 0;
        ALOGD("CPU frequency set successfully");
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        ALOGE("Failed to set CPU frequency: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleSetNpuFreq(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Setting NPU frequency for device %d, chip %d to %d MHz", request.deviceId, request.chipId, request.intValue);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    int ret = rknnsmi_set_npu_freq(request.deviceId, request.chipId, request.intValue);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = 0;
        ALOGD("NPU frequency set successfully");
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        ALOGE("Failed to set NPU frequency: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleResetDevice(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Resetting device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    int ret = rknnsmi_reset_device(request.deviceId);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = 0;
        ALOGD("Device reset successfully");
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        ALOGE("Failed to reset device: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetVersion(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting version info for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    // Get all version information (consistent with CLI tool)
    char nsmi_version[16] = "NA";
    char pcie_version[16] = "NA";
    char rc_chips_conn_version[16] = "NA";
    char ep_chips_conn_version[16] = "NA";
    char firmware_version[64] = "NA";
    
    // Get rknn-smi version
    int ret = rknnsmi_get_version(nsmi_version, sizeof(nsmi_version), NSMI_VERSION_TYPE_NSMI, 0);
    if (ret) {
        ALOGE("Failed to get smi version information");
    }
    
    // Get PCIe driver version
    ret = rknnsmi_get_version(pcie_version, sizeof(pcie_version), NSMI_VERSION_TYPE_PCIE_DRV, 0);
    if (ret) {
        ALOGE("Failed to get pcie driver version");
    }
    
    // Get RC chips connect version
    ret = rknnsmi_get_version(rc_chips_conn_version, sizeof(rc_chips_conn_version), NSMI_VERSION_TYPE_RC_CHIPS_CONNECT, 0);
    if (ret) {
        ALOGE("Failed to get RC chips connect version");
    }
    
    // Get EP chips connect version
    ret = rknnsmi_get_version(ep_chips_conn_version, sizeof(ep_chips_conn_version), NSMI_VERSION_TYPE_EP_CHIPS_CONNECT, 0);
    if (ret) {
        ALOGE("Failed to get EP chips connect version");
    }
    
    // Get firmware version
    ret = rknnsmi_get_version(firmware_version, sizeof(firmware_version), NSMI_VERSION_TYPE_FIRMWARE, request.deviceId);
    if (ret) {
        ALOGE("Failed to get firmware version for device %d", request.deviceId);
    }
    
    // Build string containing all version information
    char versionStr[512];
    snprintf(versionStr, sizeof(versionStr), 
            "rknn-smi:%s PCIe_drv:%s RC_chips:%s EP_chips:%s Firmware:%s",
            nsmi_version, pcie_version, rc_chips_conn_version, ep_chips_conn_version, firmware_version);
    
    response->status = STATUS_SUCCESS;
    response->strData = versionStr;
    ALOGD("Version info: %s", versionStr);
    
    return ::ndk::ScopedAStatus::ok();
}


// Timed task interface implementation (oneway)
::ndk::ScopedAStatus RknnSmi::registerTask(const RknnSmiRequest& request, const std::shared_ptr<IRknnSmiCallback>& callback, int32_t intervalSeconds) {
    ALOGD("RknnSmi::registerTask cmd: %d, deviceId: %d, chipId: %d, interval: %d", 
          static_cast<int>(request.cmd), request.deviceId, request.chipId, intervalSeconds);
    
    if (callback == nullptr) {
        ALOGE("Callback is null");
        return ::ndk::ScopedAStatus::ok();
    }
    
    if (intervalSeconds <= 0) {
        intervalSeconds = 5;
    }
    
    // Generate registration ID
    int32_t registrationId = generateRegistrationId();
    
    // Get or create client token
    void* clientToken = getClientToken(callback);
    
    // Create timed task
    TimedTask task;
    task.registrationId = registrationId;
    task.request = request;
    task.callback = callback;
    task.intervalSeconds = intervalSeconds;
    task.active = true;
    task.nextExecution = std::chrono::steady_clock::now();
    task.clientToken = clientToken;
    
    // Add to registered task list
    {
        std::lock_guard<std::mutex> lock(mRegisteredTasksMutex);
        mRegisteredTasks[registrationId] = task;
        ALOGD("DEBUG: Registered task %d with interval %d seconds", registrationId, intervalSeconds);
    }
    
    // Record task ID in client information
    if (clientToken) {
        std::lock_guard<std::mutex> clientLock(mClientMutex);
        auto it = mClients.find(clientToken);
        if (it != mClients.end()) {
            it->second.taskIds.push_back(registrationId);
        }
    }
    
    // Add to timed task queue
    {
        std::lock_guard<std::mutex> lock(mTimedTaskMutex);
        mTimedTaskQueue.push(task);
        ALOGD("DEBUG: Added task %d to timed task queue, queue size: %zu", 
              registrationId, mTimedTaskQueue.size());
    }
    
    // Notify worker thread
    mTimedTaskCondition.notify_one();
    
    ALOGD("DEBUG: Successfully registered task %d", registrationId);
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::unregisterTask(int32_t registrationId) {
    ALOGD("RknnSmi::unregisterTask registrationId: %d", registrationId);
    
    // Remove from registered task list
    void* clientToken = nullptr;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mRegisteredTasksMutex);
        auto it = mRegisteredTasks.find(registrationId);
        if (it != mRegisteredTasks.end()) {
            clientToken = it->second.clientToken;
            it->second.active = false; // Mark as inactive
            mRegisteredTasks.erase(it);
            ALOGD("DEBUG: Unregistered task %d from registered tasks", registrationId);
            found = true;
        } else {
            ALOGE("Task %d not found in registered tasks", registrationId);
        }
    }
    
    // Remove task ID from client information
    if (clientToken) {
        std::lock_guard<std::mutex> clientLock(mClientMutex);
        auto it = mClients.find(clientToken);
        if (it != mClients.end()) {
            auto& taskIds = it->second.taskIds;
            taskIds.erase(std::remove(taskIds.begin(), taskIds.end(), registrationId), taskIds.end());
        }
    }
    
    if (found) {
        ALOGD("DEBUG: Successfully unregistered task %d", registrationId);
    }
    
    return ::ndk::ScopedAStatus::ok(); // oneway always returns success
}

int32_t RknnSmi::generateRegistrationId() {
    return mNextRegistrationId.fetch_add(1);
}

void RknnSmi::scheduleNextExecution(TimedTask& task) {
    if (task.active) {
        task.nextExecution = std::chrono::steady_clock::now() + 
                           std::chrono::seconds(task.intervalSeconds);
        
        // Re-add to queue
        std::lock_guard<std::mutex> lock(mTimedTaskMutex);
        mTimedTaskQueue.push(task);
        ALOGD("DEBUG: Rescheduled task %d for next execution", task.registrationId);
    }
}

void RknnSmi::processTimedTasks() {
    std::vector<TimedTask> tasksToExecute;
    auto now = std::chrono::steady_clock::now();
    
    // Take expired tasks from queue
    {
        std::lock_guard<std::mutex> lock(mTimedTaskMutex);
        while (!mTimedTaskQueue.empty()) {
            const TimedTask& topTask = mTimedTaskQueue.top();
            if (topTask.nextExecution <= now) {
                tasksToExecute.push_back(topTask);
                mTimedTaskQueue.pop();
            } else {
                break; // Queue is sorted by time, later tasks are not yet due
            }
        }
    }
    
    // Execute expired tasks
    for (const auto& task : tasksToExecute) {
        // Check if task is still active
        {
            std::lock_guard<std::mutex> lock(mRegisteredTasksMutex);
            auto it = mRegisteredTasks.find(task.registrationId);
            if (it == mRegisteredTasks.end() || !it->second.active) {
                ALOGD("DEBUG: Task %d is no longer active, skipping", task.registrationId);
                continue;
            }
        }
        
        ALOGD("DEBUG: Executing timed task %d", task.registrationId);
        
        // Execute request
        RknnSmiResponse response;
        response.task_id = task.registrationId;
        response.deviceId = task.request.deviceId;
        response.chipId = task.request.chipId;
        response.cmd = task.request.cmd;
        ::ndk::ScopedAStatus status = run(task.request, &response);
        
        // Notify result through callback
        if (status.isOk()) {
            auto callbackStatus = task.callback->onCallback(response);
            if (!callbackStatus.isOk()) {
                ALOGE("ERR: onCallback failed for task %d: %s", 
                      task.registrationId, callbackStatus.getMessage());
            }
        } else {
            auto callbackStatus = task.callback->onAsyncError(task.registrationId, 
                                                           status.getServiceSpecificError(), 
                                                           status.getMessage());
            if (!callbackStatus.isOk()) {
                ALOGE("ERR: onAsyncError failed for task %d: %s", 
                      task.registrationId, callbackStatus.getMessage());
            }
        }
        
        // Reschedule next execution
        TimedTask nextTask = task;
        scheduleNextExecution(nextTask);
    }
}

::ndk::ScopedAStatus RknnSmi::handleGetChipList(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting chip list for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    uint16_t chipNum = 0;
    uint16_t chipList[MAX_CHIP_CNT];
    int ret = rknnsmi_get_chip_list(request.deviceId, &chipNum, chipList, MAX_CHIP_CNT);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = chipNum;
        response->strData = "Chip list retrieved successfully";
        ALOGD("Found %d chips for device %d", chipNum, request.deviceId);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get chip list";
        ALOGE("Failed to get chip list: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetDeviceVoltage(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting device voltage for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    uint32_t voltage;
    int ret = rknnsmi_get_device_voltage(request.deviceId, &voltage);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = voltage; // Voltage in millivolts
        ALOGD("Device voltage: %d millivolts (%.1fV)", voltage, voltage / 1000.0);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        ALOGE("Failed to get device voltage: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetChipHealth(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting chip health for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    enum NSMI_CHIP_HEALTH_STATUS health;
    int ret = rknnsmi_get_chip_health(request.deviceId, request.chipId, &health);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = static_cast<int32_t>(health);
        
        // Convert health status to string (consistent with CLI tool)
        static const char* health_status[] = {"OK", "WARNING", "ALARM", "CRITICAL", "UNKNOWN"};
        if (static_cast<int>(health) >= 0 && static_cast<int>(health) < 5) {
            response->strData = health_status[static_cast<int>(health)];
        } else {
            response->strData = "UNKNOWN";
        }
        
        ALOGD("Chip health status: %s", response->strData.c_str());
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get chip health";
        ALOGE("Failed to get chip health: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetSystemTime(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting system time for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    uint32_t time;
    int ret = rknnsmi_get_system_time(request.deviceId, request.chipId, &time);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = time; // Time in seconds since epoch
        
        // Format time as readable string (consistent with CLI tool)
        time_t raw_time = (time_t)time;
        struct tm *time_info = localtime(&raw_time);
        char time_str[64];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", time_info);
        response->strData = time_str;
        
        ALOGD("System time: %s (%u seconds)", time_str, time);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get system time";
        ALOGE("Failed to get system time: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetFanInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting fan info for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    // SMI v1.3 returns RPM and duty cycle, matching the CLI fan query.
    uint32_t fanInfo[2] = {};
    uint32_t fanInfoLen = sizeof(fanInfo);
    int ret = rknnsmi_get_fan_info(request.deviceId, NSMI_THERMAL_MODE_SPEED_RATIO,
                                 0, fanInfo, &fanInfoLen);
    if (ret == RKNNSMI_SUCCESS && fanInfoLen != sizeof(fanInfo)) {
        ALOGE("Unexpected fan info length: %u", fanInfoLen);
        ret = RKNNSMI_ERR_PARAMETER;
    }
    const uint32_t fanSpeed = fanInfo[0];

    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = fanInfo[0]; // Fan speed in RPM
        response->strData = "Fan info retrieved successfully";
        ALOGD("Fan speed: %u RPM, duty cycle: %u%%, len: %u",
              fanInfo[0], fanInfo[1], fanInfoLen);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get fan info";
        ALOGE("Failed to get fan info: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetPcieInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting PCIe info for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct nsmi_pcie_info pcieInfo;
    int ret = rknnsmi_get_pcie_info(request.deviceId, request.chipId, &pcieInfo);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "PCIe info retrieved successfully";
        // Serialize PCIe information to strData
        char infoStr[256];
        snprintf(infoStr, sizeof(infoStr), 
                "DevAlive:%s VendorID:0x%04X DeviceID:0x%04X SubVendorID:0x%04X SubDeviceID:0x%04X BDF:%02X:%02X.%X",
                pcieInfo.dev_is_alive ? "true" : "false",
                pcieInfo.vendor_id, pcieInfo.device_id, pcieInfo.sub_vendor_id, pcieInfo.sub_device_id,
                pcieInfo.bdf_bus_id, pcieInfo.bdf_device_id, pcieInfo.bdf_func_id);
        response->strData = infoStr;
        ALOGD("xxPCIe info: %s", infoStr);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get PCIe info";
        ALOGE("Failed to get PCIe info: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetPcieErrEventCount(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting PCIe error event count for device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    struct pcie_err_event_count errEventCount;
    int ret = rknnsmi_get_pcie_err_event_count(request.deviceId, &errEventCount);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        
        // Serialize PCIe error count to strData (consistent with CLI tool)
        char infoStr[1024];
        snprintf(infoStr, sizeof(infoStr), 
                "EBUF_Overflow:%d EBUF_UnderRun:%d Decode_Error:%d Running_Disparity:%d "
                "SKP_OS_Parity:%d Sync_Header:%d CTL_SKP_OS_Parity:%d Detect_EI_Infer:%d "
                "Receiver_Error:%d RX_Recovery_Request:%d N_FTS_Timeout:%d Framing_Error:%d "
                "Deskew_Error:%d Bad_TLP:%d LRC_Error:%d Bad_DLLP:%d Replay_Number_Rollover:%d "
                "Replay_Timeout:%d RX_NAK_DLLP:%d TX_NAK_DLLP:%d Retry_TLP:%d FC_Timeout:%d "
                "Poisoned_TLP:%d ECR_Error:%d Unsupported_Request:%d Completer_Abort:%d "
                "Completion_Timeout:%d Redundant_Phase:%d",
                errEventCount.ebuf_overflow, errEventCount.ebuf_under_run, errEventCount.decode_error,
                errEventCount.running_disparity_error, errEventCount.skp_os_parity_error,
                errEventCount.sync_header_error, errEventCount.ctl_skp_os_parity_error,
                errEventCount.detect_ei_infer, errEventCount.receiver_error, errEventCount.rx_recovery_request,
                errEventCount.n_fts_timeout, errEventCount.framing_error, errEventCount.deskew_error,
                errEventCount.bad_tlp, errEventCount.lrc_error, errEventCount.bad_dllp,
                errEventCount.replay_number_rollover, errEventCount.replay_timeout, errEventCount.rx_nak_dllp,
                errEventCount.tx_nak_dllp, errEventCount.retry_tlp, errEventCount.fc_timeout,
                errEventCount.poisoned_tlp, errEventCount.ecr_error, errEventCount.unsupported_request,
                errEventCount.completer_abort, errEventCount.completion_timeout, errEventCount.redundant_phase);
        response->strData = infoStr;
        
        ALOGD("PCIe error event count retrieved for device %d", request.deviceId);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get PCIe error event count";
        ALOGE("Failed to get PCIe error event count: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetResetReason(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting reset reason for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    enum NSMI_RESET_REASON reason;
    int ret = rknnsmi_get_reset_reason(request.deviceId, request.chipId, &reason);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = static_cast<int32_t>(reason);
        
        // Convert reset reason to string (consistent with CLI tool)
        static const char* reset_reason_str[] = {
            "NPOR", "SOFT", "TSADC", "SUBSOC_WDT", "VRV0_WDT", "VRV1_WDT", "CRC_CHECK"
        };
        if (static_cast<int>(reason) >= 0 && static_cast<int>(reason) < 7) {
            response->strData = reset_reason_str[static_cast<int>(reason)];
        } else {
            response->strData = "UNKNOWN";
        }
        
        ALOGD("Reset reason: %s", response->strData.c_str());
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get reset reason";
        ALOGE("Failed to get reset reason: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetWorkMode(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting work mode for device %d, chip %d", request.deviceId, request.chipId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    enum NSMI_WORK_MODE workMode;
    int ret = rknnsmi_get_work_mode(request.deviceId, request.chipId, &workMode);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = static_cast<int32_t>(workMode);
        
        // Convert work mode to string (consistent with CLI tool)
        static const char* mode_str[] = {"EFFICIENT", "NORMAL", "PERFORMANCE", "UNDEFINED"};
        if (static_cast<int>(workMode) >= 0 && static_cast<int>(workMode) < 4) {
            response->strData = mode_str[static_cast<int>(workMode)];
        } else {
            response->strData = "UNDEFINED";
        }
        
        ALOGD("Work mode: %s", response->strData.c_str());
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get work mode";
        ALOGE("Failed to get work mode: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleSetWorkMode(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Setting work mode for device %d, chip %d to %d", request.deviceId, request.chipId, request.intValue);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    enum NSMI_WORK_MODE workMode = static_cast<enum NSMI_WORK_MODE>(request.intValue);
    int ret = rknnsmi_set_work_mode(request.deviceId, request.chipId, workMode);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Work mode set successfully";
        ALOGD("Work mode set to %d", static_cast<int>(workMode));
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to set work mode";
        ALOGE("Failed to set work mode: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleSetLogLevel(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Setting log level for device %d, chip %d to %d", request.deviceId, request.chipId, request.intValue);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    // Assume request.intValue contains combination of module and log level
    // Need to parse parameters according to actual requirements
    enum NSMI_LOG_MODULE module = NSMI_LOG_MODULE_NSMI_HOST; // Default host side
    uint16_t level = static_cast<uint16_t>(request.intValue & 0xFFFF);
    
    int ret = rknnsmi_set_log_level(module, request.deviceId, request.chipId, level);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Log level set successfully";
        ALOGD("Log level set to %d", level);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to set log level";
        ALOGE("Failed to set log level: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleHwResetDevice(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Hardware resetting device %d", request.deviceId);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    int ret = rknnsmi_hw_reset_device(request.deviceId);
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Hardware reset initiated successfully";
        ALOGD("Hardware reset initiated for device %d", request.deviceId);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to initiate hardware reset";
        ALOGE("Failed to initiate hardware reset: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleCollectLog(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Collecting log for device %d, log type %d", request.deviceId, request.intValue);
    
    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }
    
    uint16_t logType = static_cast<uint16_t>(request.intValue);
    
    // Use default log directory if client doesn't provide or provides empty string
    // Try multiple possible directories in order of priority
    const char* defaultDirs[] = {"/sdcard", "/data", "/tmp", "/cache"};
    const char* logDir = "/sdcard";
    
    if (!request.strParam.empty()) {
        logDir = request.strParam.c_str();
    } else {
        // Try to find writable directory
        for (const char* dir : defaultDirs) {
            if (access(dir, W_OK) == 0) {
                logDir = dir;
                break;
            }
        }
    }
    
    ALOGD("Using log directory: %s", logDir);
    
    int ret = rknnsmi_collect_log(request.deviceId, logType, const_cast<char*>(logDir));
    
    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Log collection completed successfully";
        ALOGD("Log collection completed for device %d, type %d, dir %s", request.deviceId, logType, logDir);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to collect log";
        ALOGE("Failed to collect log: %d", ret);
    }
    
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleRepeatInfo(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting repeat info for device %d, chip %d", request.deviceId, request.chipId);

    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }

    std::stringstream infoStream;
    bool hasError = false;

    uint32_t time;
    int ret = rknnsmi_get_system_time(request.deviceId, request.chipId, &time);
    if (ret == RKNNSMI_SUCCESS) {
        time_t raw_time = (time_t)time;
        struct tm *time_info = localtime(&raw_time);
        char time_str[64];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", time_info);
        infoStream << "\nSystemTime:" << time_str << "\n";
    } else {
        infoStream << "\nSystemTime:ERROR\n";
        hasError = true;
    }

    enum NSMI_CHIP_HEALTH_STATUS health;
    ret = rknnsmi_get_chip_health(request.deviceId, request.chipId, &health);
    if (ret == RKNNSMI_SUCCESS) {
        static const char* health_status[] = {"OK", "WARNING", "ALARM", "CRITICAL", "UNKNOWN"};
        const char* healthStr = (static_cast<int>(health) >= 0 && static_cast<int>(health) < 5)
                               ? health_status[static_cast<int>(health)] : "UNKNOWN";
        infoStream << "ChipHealth:" << healthStr << "\n";
    } else {
        infoStream << "ChipHealth:ERROR\n";
        hasError = true;
    }

    int32_t temperature;
    ret = rknnsmi_get_chip_temperature(request.deviceId, request.chipId, &temperature);
    if (ret == RKNNSMI_SUCCESS) {
        infoStream << "ChipTemperature:" << temperature << "\n";
    } else {
        infoStream << "ChipTemperature:ERROR\n";
        hasError = true;
    }

    enum NSMI_WORK_MODE workMode;
    ret = rknnsmi_get_work_mode(request.deviceId, request.chipId, &workMode);
    if (ret == RKNNSMI_SUCCESS) {
        static const char* mode_str[] = {"EFFICIENT", "NORMAL", "PERFORMANCE", "UNDEFINED"};
        const char* modeStr = (static_cast<int>(workMode) >= 0 && static_cast<int>(workMode) < 4)
                             ? mode_str[static_cast<int>(workMode)] : "UNDEFINED";
        infoStream << "WorkMode:" << modeStr << "\n";
    } else {
        infoStream << "WorkMode:ERROR\n";
        hasError = true;
    }

    struct nsmi_npu_info npu_info;
    ret = rknnsmi_get_npu_info(request.deviceId, request.chipId, &npu_info);
    if (ret == RKNNSMI_SUCCESS) {
        infoStream << "NpuFreq:" << npu_info.cur_freq
                   << " NpuCores:" << npu_info.core_cnt
                   << " NpuUtil:" << npu_info.util_rate << "\n";
    } else {
        infoStream << "NpuInfo:ERROR\n";
        hasError = true;
    }

    struct nsmi_cpu_info cpu_info;
    ret = rknnsmi_get_cpu_info(request.deviceId, request.chipId, &cpu_info);
    if (ret == RKNNSMI_SUCCESS) {
        infoStream << "CpuFreq:" << cpu_info.cur_freq
                   << " CpuCores:" << cpu_info.core_cnt
                   << " CpuUtil:" << cpu_info.util_rate << "\n";
    } else {
        infoStream << "CpuInfo:ERROR\n";
        hasError = true;
    }

    struct nsmi_memory_info memory_info;
    ret = rknnsmi_get_memory_info(request.deviceId, request.chipId, &memory_info);
    if (ret == RKNNSMI_SUCCESS) {
        infoStream << "TotalMem:" << (memory_info.total_size / (1024 * 1024))
                   << " FreeMem:" << (memory_info.free_size / (1024 * 1024))
                   << " MemUtil:" << memory_info.util_rate
                   << " MemFreq:" << memory_info.cur_freq << "\n";
    } else {
        infoStream << "MemoryInfo:ERROR\n";
        hasError = true;
    }

    uint32_t power;
    ret = rknnsmi_get_device_power(request.deviceId, &power);
    if (ret == RKNNSMI_SUCCESS) {
        infoStream << "DevicePower:" << power << " ";
    } else {
        infoStream << "DevicePower:ERROR ";
        hasError = true;
    }

    response->status = hasError ? STATUS_FAILED : STATUS_SUCCESS;
    response->strData = infoStream.str();
    response->cmd = RknnSmiCmd::CMD_REPEAT_INFO;

    ALOGD("Repeat info completed: %s", response->strData.c_str());

    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleGetPrefillMode(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Getting prefill mode for device %d, chip %d", request.deviceId, request.chipId);

    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }

    enum NSMI_PREFILL_MODE prefill_mode;
    int ret = rknnsmi_get_prefill_mode(request.deviceId, request.chipId, &prefill_mode);

    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->intValue = prefill_mode;

        // Convert prefill mode to string
        static const char* mode_str[] = {"OFF", "ON", "AUTO", "UNDEFINED"};
        if (static_cast<int>(prefill_mode) >= 0 && static_cast<int>(prefill_mode) < 4) {
            response->strData = mode_str[static_cast<int>(prefill_mode)];
        } else {
            response->strData = "UNDEFINED";
        }

        ALOGD("Prefill mode: %s", response->strData.c_str());
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to get prefill mode";
        ALOGE("Failed to get prefill mode: %d", ret);
    }

    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleSetPrefillMode(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Setting prefill mode for device %d, chip %d to %d", request.deviceId, request.chipId, request.intValue);

    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }

    enum NSMI_PREFILL_MODE mode = static_cast<enum NSMI_PREFILL_MODE>(request.intValue);
    int ret = rknnsmi_set_prefill_mode(request.deviceId, request.chipId, mode);

    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Prefill mode set successfully";
        ALOGD("Prefill mode set to %d", static_cast<int>(mode));
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to set prefill mode";
        ALOGE("Failed to set prefill mode: %d", ret);
    }

    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleSuspendDevice(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Suspending device %d, chip %d, mode %d", request.deviceId, request.chipId, request.intValue);

    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }

    uint8_t suspendMode = static_cast<uint8_t>(request.intValue);
    int ret = rknnsmi_suspend_device(request.deviceId, request.chipId, suspendMode);

    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Successfully suspend device";
        ALOGD("Device %d suspended successfully, mode %d", request.deviceId, suspendMode);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to suspend device";
        ALOGE("Failed to suspend device %d: %d", request.deviceId, ret);
    }

    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus RknnSmi::handleWakeupDevice(const RknnSmiRequest& request, RknnSmiResponse* response) {
    ALOGD("Waking up device %d, chip %d", request.deviceId, request.chipId);

    if (!mInitialized) {
        ALOGE("RKNN-SMI not initialized");
        response->status = STATUS_FAILED;
        return ::ndk::ScopedAStatus::ok();
    }

    int ret = rknnsmi_wakeup_device(request.deviceId, request.chipId);

    if (ret == RKNNSMI_SUCCESS) {
        response->status = STATUS_SUCCESS;
        response->strData = "Successfully wakeup device";
        ALOGD("Device %d wakeup successfully", request.deviceId);
    } else {
        response->status = STATUS_FAILED;
        response->intValue = ret;
        response->strData = "Failed to wakeup device";
        ALOGE("Failed to wakeup device %d: %d", request.deviceId, ret);
    }

    return ::ndk::ScopedAStatus::ok();
}

}  // namespace impl
}  // namespace rknnsmi
}  // namespace aidl
}  // namespace rockchip
}  // namespace aidl
