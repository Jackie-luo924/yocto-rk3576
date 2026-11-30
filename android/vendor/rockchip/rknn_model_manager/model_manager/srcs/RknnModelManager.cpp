#include "RknnModelManager.h"

#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <android-base/logging.h>
#include <json/json.h>
#include <iostream>
#include <sstream>
#include <chrono>

namespace {
std::string fdToPath(int fd) {
    char linkPath[64];
    snprintf(linkPath, sizeof(linkPath), "/proc/self/fd/%d", fd);
    char target[PATH_MAX];
    ssize_t len = readlink(linkPath, target, sizeof(target) - 1);
    if (len < 0) {
        return std::string("unknown(") + strerror(errno) + ")";
    }
    target[len] = '\0';
    return std::string(target);
}
} // namespace

RknnModelManager::RknnModelManager() {}

RknnModelManager::~RknnModelManager() {
    unloadModel();
    // Close registered FDs
    std::lock_guard<std::mutex> lock(mMutex);
    for (auto& pair : mRegisteredModels) {
        for (auto& fdPair : pair.second.indexToFd) {
            close(fdPair.second);
        }
    }
}

bool RknnModelManager::registerModel(const Json::Value& jsonConfig, const std::vector<int>& fds, rockchip::modelmanager::ModelBasicInfo* basicInfo) {
    std::lock_guard<std::mutex> lock(mMutex);

    // Extract name from jsonConfig if possible, assuming standard rkllm3 structure
    // { "models": { "NAME": { ... } } }
    std::string name;
    if (jsonConfig.isMember("models") && jsonConfig["models"].isObject()) {
        auto memberNames = jsonConfig["models"].getMemberNames();
        if (!memberNames.empty()) {
            name = memberNames[0]; // Use the first key as model name
        }
    }

    if (name.empty() && jsonConfig.isMember("name")) {
        name = jsonConfig["name"].asString();
    }

    if (name.empty()) {
        LOG(ERROR) << "Cannot determine model name from registration config";
        return false;
    }

    // If model exists, close old FDs
    auto it = mRegisteredModels.find(name);
    if (it != mRegisteredModels.end()) {
        LOG(INFO) << "Updating registered model: " << name;
        for (auto& fdPair : it->second.indexToFd) {
            close(fdPair.second);
        }
        mRegisteredModels.erase(it);
    } else {
        LOG(INFO) << "Registering new model: " << name;
    }

    RegisteredModelInfo info;
    info.name = name;
    if (jsonConfig.isMember("models") && jsonConfig["models"].isObject() && jsonConfig["models"].isMember(name)) {
        Json::Value model = jsonConfig["models"][name];
        info.basicInfo.set_name(name);
        if (model.isMember("alias")) {
            info.basicInfo.set_alias(model["alias"].asString());
        }
        if (model.isMember("memory")) {
            info.basicInfo.set_memory(model["memory"].asInt());
        }
        else {
            info.basicInfo.set_memory(0);
        }
    }
    info.baseConfig = jsonConfig; // Store the raw config structure

    for (size_t i = 0; i < fds.size(); ++i) {
        info.indexToFd[static_cast<int>(i)] = dup(fds[i]);
    }

    mRegisteredModels[name] = info;
    if (basicInfo) {
        basicInfo->CopyFrom(info.basicInfo);
    }
    return true;
}

void RknnModelManager::updateModelStatus(const std::string& modelName, RknnEvent event) {
    RknnCallback cb;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        cb = mCallback;
    }

    if (cb) {
        cb(event, modelName);
    }

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (event == RknnEvent::NOTIFY_LOAD_SUCCESS) {
            mCurrentModelName = modelName;
        } else if (event == RknnEvent::NOTIFY_UNLOAD_COMPLETE) {
            mCurrentModelName = "";
        }
    }
}

void RknnModelManager::setCallback(RknnCallback callback) {
    std::lock_guard<std::mutex> lock(mMutex);
    mCallback = callback;
}

bool RknnModelManager::allowModelLoad(const std::string& modelName) const {
    RknnCallback cb;
    {
        std::unique_lock<std::mutex> lock(mMutex);
        auto it = mRegisteredModels.find(modelName);
        if (it == mRegisteredModels.end()) {
            return false;
        }
        cb = mCallback;
    }

    if (cb) {
        return cb(RknnEvent::CHECK_LOAD_MODEL, modelName);
    }
    return true;
}

bool RknnModelManager::prepareModel(const std::string& modelName, int targetPort, std::string& outConfigJson) {
    std::lock_guard<std::mutex> lock(mMutex);

    if (mCurrentModelName == modelName) {
        return true;
    }

    mCurrentModelName = "";

    // Check registered models first
    auto it = mRegisteredModels.find(modelName);
    if (it != mRegisteredModels.end()) {
        LOG(INFO) << "Using registered model: " << modelName;
        outConfigJson = createModelConfig(it->second, targetPort);
        if (outConfigJson.empty()) {
            LOG(ERROR) << "Failed to create configuration for model: " << modelName;
            return false;
        }
        mCurrentModelName = modelName;
        return true;
    }

    LOG(ERROR) << "Model not registered: " << modelName;
    return false;
}

void RknnModelManager::unloadModel() {
    std::lock_guard<std::mutex> lock(mMutex);
    for (auto& pair : mRegisteredModels) {
        // Only reset file position if the model is the current one
        if (pair.first == mCurrentModelName) {
            for (auto& fdPair : pair.second.indexToFd) {
                int fd = fdPair.second;
                if (lseek(fd, 0, SEEK_SET) < 0) {
                    LOG(ERROR) << "Failed to reset FD " << fd << " for model " << pair.first << ": " << strerror(errno);
                }
            }
        }
    }
    mCurrentModelName = "";
}

bool RknnModelManager::isModelLoaded(const std::string& modelName) const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (modelName.empty()) {
        return false;
    }
    return mCurrentModelName == modelName;
}

std::string RknnModelManager::getCurrentModelName() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mCurrentModelName;
}

void RknnModelManager::dump(int fd) {
    std::string output = dumpToString();
    write(fd, output.c_str(), output.length());
}

std::string RknnModelManager::dumpToString() {
    std::lock_guard<std::mutex> lock(mMutex);
    std::stringstream ss;
    ss << "RknnModelManager Status:\n";
    ss << "  Current Loaded Model: " << (mCurrentModelName.empty() ? "None" : mCurrentModelName) << "\n";
    ss << "  Registered Models (" << mRegisteredModels.size() << "):\n";
    for (const auto& pair : mRegisteredModels) {
        ss << "    - " << pair.first << " (FDs: " << pair.second.indexToFd.size() << ")\n";

        std::string jsonStr = createModelConfig(pair.second, 0, true);
        ss << "      Config:\n" << jsonStr << "\n";
    }
    return ss.str();
}

std::string RknnModelManager::listModels() const {
    std::lock_guard<std::mutex> lock(mMutex);
    Json::Value root;
    root["object"] = "list";

    Json::Value data(Json::arrayValue);

    long long now = std::chrono::seconds(std::time(NULL)).count();

    for (const auto& pair : mRegisteredModels) {
        Json::Value model;
        model["id"] = pair.first;
        model["object"] = "model";
        model["created"] = (Json::UInt64)now; // Placeholder creation time
        model["owned_by"] = "rknn";
        data.append(model);
    }
    root["data"] = data;

    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, root);
}

std::vector<std::string> RknnModelManager::getRegisteredModelNames() const {
    std::lock_guard<std::mutex> lock(mMutex);
    std::vector<std::string> names;
    names.reserve(mRegisteredModels.size());
    for (const auto& pair : mRegisteredModels) {
        names.push_back(pair.first);
    }
    return names;
}

std::vector<std::string> RknnModelManager::getRunningModelNames() const {
    std::lock_guard<std::mutex> lock(mMutex);
    std::vector<std::string> names;
    if (!mCurrentModelName.empty()) {
        names.push_back(mCurrentModelName);
    }
    return names;
}

Json::Value RknnModelManager::getModelConfig(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mMutex);
    auto it = mRegisteredModels.find(name);
    if (it != mRegisteredModels.end()) {
        return it->second.baseConfig;
    }
    return Json::Value();
}

bool RknnModelManager::getModelBasicInfo(const std::string& name, rockchip::modelmanager::ModelBasicInfo* basicInfo) const {
    std::lock_guard<std::mutex> lock(mMutex);
    auto it = mRegisteredModels.find(name);
    if (it != mRegisteredModels.end()) {
        basicInfo->CopyFrom(it->second.basicInfo);
        return true;
    }
    return false;
}

bool RknnModelManager::assignTargetDeviceIdToModel(const std::string& modelName, const std::string& targetDeviceId) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (targetDeviceId.empty() || modelName.empty()) {
        LOG(ERROR) << "Invalid target device ID or model name: " << targetDeviceId << " " << modelName;
        return false;
    }
    auto it = mRegisteredModels.find(modelName);
    if (it != mRegisteredModels.end()) {
        it->second.targetDeviceId = targetDeviceId;
        return true;
    }
    return false;
}

std::string RknnModelManager::createModelConfig(const RegisteredModelInfo& info, int port, bool debug) {
    // Use the baseConfig as the template
    Json::Value root = info.baseConfig;

    // Override or set runtime parameters
    root["host"] = "127.0.0.1";
    root["port"] = port;
    // root["timeout"] = 30; // Keep what's in baseConfig or default?
    // If client didn't send timeout, we could set it, but if they did, we shouldn't overwrite?
    // Let's enforce essential runtime params for the server environment.
    if (!root.isMember("timeout")) {
        root["timeout"] = 30;
    }

    if (!info.targetDeviceId.empty()) {
        root["device-id"] = info.targetDeviceId;
    }

    // Skip resetting file position if the model is not the current one
    if (info.name != mCurrentModelName) {
        // Reset file position of all FDs before patching
        for (const auto& pair : info.indexToFd) {
            int fd = pair.second;

            // Only reset file position if not in debug mode
            if (!debug) {
                if (lseek(fd, 0, SEEK_SET) < 0) {
                    LOG(ERROR) << "Failed to reset FD " << fd << " (index " << pair.first << ") position: " << strerror(errno);
                    return "";
                }
            }

            // If formatting is requested, do some test read to ensure the FD is valid
            if (debug) {
                char buffer[16];
                ssize_t bytesRead = read(fd, buffer, 16);
                if (bytesRead < 0) {
                    return "Failed to read from FD " + std::to_string(fd) + " (index " + std::to_string(pair.first) + "): " + strerror(errno);
                } else if (bytesRead == 0) {
                    return "FD " + std::to_string(fd) + " (index " + std::to_string(pair.first) + ") is at EOF or empty";
                }
                // Reset file position after test read
                if (lseek(fd, 0, SEEK_SET) < 0) {
                    return "Failed to reset FD " + std::to_string(fd) + " (index " + std::to_string(pair.first) + ") position: " + strerror(errno);
                }
            }
        }
    }

    // Recursively patch FDs in the JSON structure
    // We know FDs are represented as "idx_N" strings in the JSON
    std::map<int, std::string> indexToValue;
    for (const auto& pair : info.indexToFd) {
        indexToValue[pair.first] = debug ? fdToPath(pair.second) : std::to_string(pair.second);
        // indexToValue[pair.first] = fdToPath(pair.second);
    }
    patchFdsInJson(root, indexToValue);

    Json::StreamWriterBuilder builder;
    builder["indentation"] = debug ? "  " : "";
    builder["precision"] = 6;
    return Json::writeString(builder, root);
}

void RknnModelManager::patchFdsInJson(Json::Value& value, const std::map<int, std::string>& indexToValue) {
    if (value.isString()) {
        std::string val = value.asString();
        if (val.rfind("idx_", 0) == 0) { // Starts with idx_
            char* end;
            long idx = strtol(val.substr(4).c_str(), &end, 10);
            if (*end == '\0') { // Conversion successful
                auto it = indexToValue.find(static_cast<int>(idx));
                if (it != indexToValue.end()) {
                    value = it->second;
                }
            }
        }
    } else if (value.isObject()) {
        for (auto& key : value.getMemberNames()) {
            patchFdsInJson(value[key], indexToValue);
        }
    } else if (value.isArray()) {
        for (Json::ArrayIndex i = 0; i < value.size(); ++i) {
            patchFdsInJson(value[i], indexToValue);
        }
    }
}
