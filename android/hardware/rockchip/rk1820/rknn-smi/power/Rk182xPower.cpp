/* Copyright (C) 2026 Rockchip Electronics Co., Ltd. */
#define LOG_TAG "RK182xPower"

#include "Rk182xPower.h"

#include <aidl/rockchip/aidl/rknnsmi/BnRknnSmiCallback.h>
#include <aidl/rockchip/aidl/rknnsmi/IRknnSmi.h>
#include <aidl/rockchip/aidl/rknnsmi/RknnSmiCmd.h>
#include <aidl/rockchip/aidl/rknnsmi/RknnSmiRequest.h>
#include <android/binder_auto_utils.h>
#include <android/binder_manager.h>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <log/log.h>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace android::system::suspend::V1_0 {
namespace {

using ::aidl::rockchip::aidl::rknnsmi::BnRknnSmiCallback;
using ::aidl::rockchip::aidl::rknnsmi::IRknnSmi;
using ::aidl::rockchip::aidl::rknnsmi::RknnSmiCmd;
using ::aidl::rockchip::aidl::rknnsmi::RknnSmiRequest;
using ::aidl::rockchip::aidl::rknnsmi::RknnSmiResponse;

struct Rk182xTarget {
    uint16_t deviceId;
    uint16_t chipId;
};

class PowerCallback final : public BnRknnSmiCallback {
public:
    ::ndk::ScopedAStatus onCallback(const RknnSmiResponse& response) override {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mResponse = response;
            mDone = true;
        }
        mCondition.notify_one();
        return ::ndk::ScopedAStatus::ok();
    }

    ::ndk::ScopedAStatus onAsyncComplete(int64_t, const RknnSmiResponse&) override {
        return ::ndk::ScopedAStatus::ok();
    }

    ::ndk::ScopedAStatus onAsyncError(int64_t, int32_t, const std::string&) override {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mDone = true;
        }
        mCondition.notify_one();
        return ::ndk::ScopedAStatus::ok();
    }

    ::ndk::ScopedAStatus onAsyncProgress(int64_t, int32_t) override {
        return ::ndk::ScopedAStatus::ok();
    }

    bool wait(RknnSmiResponse* response) {
        std::unique_lock<std::mutex> lock(mMutex);
        if (!mCondition.wait_for(lock, std::chrono::seconds(5), [this] { return mDone; })) {
            return false;
        }
        if (response != nullptr) {
            *response = mResponse;
        }
        return true;
    }

private:
    std::mutex mMutex;
    std::condition_variable mCondition;
    bool mDone = false;
    RknnSmiResponse mResponse;
};

bool parseIdToken(const std::string& token, const char* prefix, uint16_t* id) {
    const std::string prefixString(prefix);
    if (token.compare(0, prefixString.size(), prefixString) != 0) {
        return false;
    }

    const std::string valueString = token.substr(prefixString.size());
    if (valueString.empty()) {
        return false;
    }

    char* end = nullptr;
    errno = 0;
    const unsigned long value = std::strtoul(valueString.c_str(), &end, 10);
    if (errno != 0 || end == valueString.c_str() || *end != '\0' ||
        value > static_cast<unsigned long>(std::numeric_limits<uint16_t>::max())) {
        return false;
    }

    *id = static_cast<uint16_t>(value);
    return true;
}

bool runRk182xCommand(const std::shared_ptr<IRknnSmi>& service,
                      RknnSmiCmd command, uint16_t deviceId, uint16_t chipId = 0,
                      RknnSmiResponse* responseOut = nullptr) {
    if (service == nullptr) {
        return false;
    }

    RknnSmiRequest request;
    request.cmd = command;
    request.deviceId = deviceId;
    request.chipId = chipId;
    request.intValue = 0;

    constexpr int kWakeupAttempts = 3;
    constexpr auto kWakeupRetryDelay = std::chrono::milliseconds(200);
    const int maxAttempts = command == RknnSmiCmd::CMD_WAKEUP_DEVICE ? kWakeupAttempts : 1;

    for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
        auto callback = ndk::SharedRefBase::make<PowerCallback>();
        ::ndk::ScopedAStatus status = service->runOnce(request, callback);
        if (!status.isOk()) {
            ALOGE("RK182x command %d device %u failed to send: %s",
                  static_cast<int>(command), deviceId, status.getDescription().c_str());
            return false;
        }

        RknnSmiResponse response;
        if (!callback->wait(&response)) {
            ALOGE("RK182x command %d device %u chip %u timed out", static_cast<int>(command),
                  deviceId, chipId);
            return false;
        }
        if (responseOut != nullptr) {
            *responseOut = response;
        }
        if (response.status == IRknnSmi::STATUS_SUCCESS) {
            if (attempt > 1) {
                ALOGI("RK182x wakeup recovered on attempt %d for device %u chip %u", attempt,
                      deviceId, chipId);
            }
            return true;
        }

        ALOGE("RK182x command %d device %u chip %u failed on attempt %d/%d, code=%d, message=%s",
              static_cast<int>(command), deviceId, chipId, attempt, maxAttempts,
              response.intValue, response.strData.c_str());
        if (attempt < maxAttempts) {
            std::this_thread::sleep_for(kWakeupRetryDelay);
        }
    }
    return false;
}

bool getRk182xTargets(const std::shared_ptr<IRknnSmi>& service,
                      std::vector<Rk182xTarget>* targets) {
    if (targets == nullptr) {
        return false;
    }
    targets->clear();

    RknnSmiResponse response;
    if (!runRk182xCommand(service, RknnSmiCmd::CMD_GET_DEVICE_LIST, 0, 0, &response)) {
        ALOGE("RK182x: failed to query device list");
        return false;
    }

    std::istringstream list(response.strData);
    std::string token;
    uint16_t currentDeviceId = 0;
    bool haveDevice = false;
    while (list >> token) {
        uint16_t id = 0;
        if (parseIdToken(token, "Device_ID:", &id)) {
            currentDeviceId = id;
            haveDevice = true;
        } else if (haveDevice && parseIdToken(token, "Chip_ID:", &id)) {
            targets->push_back({currentDeviceId, id});
        }
    }

    if (targets->empty()) {
        ALOGE("RK182x: device list contains no usable device/chip: %s",
              response.strData.c_str());
        return false;
    }

    ALOGI("RK182x: found %zu device/chip targets: %s", targets->size(),
          response.strData.c_str());
    return true;
}

bool setRk182xAwake(bool awake, std::vector<Rk182xTarget>* completedTargets = nullptr) {
    const char* operation = awake ? "wakeup" : "suspend";
    const std::string serviceName = "rockchip.aidl.rknnsmi.IRknnSmi/default";
    ndk::SpAIBinder binder(AServiceManager_waitForService(serviceName.c_str()));
    if (binder == nullptr) {
        ALOGE("RK182x %s: RKNN SMI service is unavailable", operation);
        return false;
    }
    auto service = IRknnSmi::fromBinder(binder);
    if (service == nullptr) {
        ALOGE("RK182x %s: failed to create RKNN SMI client", operation);
        return false;
    }

    std::vector<Rk182xTarget> targets;
    if (awake && completedTargets != nullptr) {
        targets = *completedTargets;
        if (targets.empty()) {
            return true;
        }
    } else if (!getRk182xTargets(service, &targets)) {
        return false;
    }

    if (!awake && completedTargets != nullptr) {
        completedTargets->clear();
    }

    bool success = true;
    for (const Rk182xTarget& target : targets) {
        const RknnSmiCmd command = awake ? RknnSmiCmd::CMD_WAKEUP_DEVICE
                                         : RknnSmiCmd::CMD_SUSPEND_DEVICE;
        if (!runRk182xCommand(service, command, target.deviceId, target.chipId)) {
            ALOGE("RK182x %s: device %u, chip %u failed", operation, target.deviceId,
                  target.chipId);
            success = false;
        } else {
            if (!awake && completedTargets != nullptr) {
                completedTargets->push_back(target);
            }
            ALOGI("RK182x %s: device %u, chip %u complete", operation, target.deviceId,
                  target.chipId);
        }
    }
    return success;
}

}  // namespace

bool suspendWithRk182x(const std::function<bool()>& suspendHost) {
    std::vector<Rk182xTarget> suspendedTargets;
    if (!setRk182xAwake(false, &suspendedTargets)) {
        // A failed command may already have suspended some targets. Restore only
        // those targets and abort this host suspend attempt.
        ALOGE("RK182x suspend failed; aborting host STR and restoring devices");
        if (!setRk182xAwake(true, &suspendedTargets)) {
            ALOGE("RK182x rollback wakeup failed");
        }
        errno = EIO;
        return false;
    }

    // This write returns after resume, or immediately if kernel suspend fails.
    const bool suspended = suspendHost();
    const int suspendErrno = errno;
        ALOGI("RK182x host suspend returned: success=%d, errno=%d (%s)", suspended,
            suspendErrno, std::strerror(suspendErrno));

    // Restore the targets suspended before the host suspend.
    const bool restored = setRk182xAwake(true, &suspendedTargets);
    if (!restored) {
        ALOGE("RK182x wakeup failed after host STR attempt");
    }
    errno = suspended ? (restored ? suspendErrno : EIO) : suspendErrno;
    return suspended && restored;
}

}  // namespace android::system::suspend::V1_0
