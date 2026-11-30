#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <memory>
#include <map>
#include <functional>
#include <json/json.h>

#include <model_manager.pb.h>

namespace Json {
    class Value;
}

enum class RknnEvent {
    CHECK_LOAD_MODEL,
    NOTIFY_LOAD_SUCCESS,
    NOTIFY_UNLOAD_COMPLETE,
    NOTIFY_LAST_REQUESTED,
    NOTIFY_LOAD_FAILED
};

using RknnCallback = std::function<bool(RknnEvent event, const std::string& modelName)>;

struct RegisteredModelInfo {
    std::string name;
    rockchip::modelmanager::ModelBasicInfo basicInfo;
    Json::Value baseConfig; // 存储注册时传来的基础配置（可能包含文件FD索引）
    std::string targetDeviceId;
    std::map<int, int> indexToFd; // index -> duplicated fd
};

class RknnModelManager {
public:
    RknnModelManager();
    ~RknnModelManager();

    // Register a model with JSON config and FDs
    bool registerModel(const Json::Value& jsonConfig, const std::vector<int>& fds, rockchip::modelmanager::ModelBasicInfo* basicInfo);

    // Check if a model is registered or allowed to be loaded
    bool allowModelLoad(const std::string& modelName) const;

    // Prepare model for loading
    bool prepareModel(const std::string& modelName, int targetPort, std::string& outConfigJson);

    // Clean up resources for the currently loaded model
    void unloadModel();

    // Check if a model is currently loaded
    bool isModelLoaded(const std::string& modelName) const;

    // Update model status
    void updateModelStatus(const std::string& modelName, RknnEvent event);

    std::string getCurrentModelName() const;

    bool assignTargetDeviceIdToModel(const std::string& modelName, const std::string& targetDeviceId);

    // Dump debug info
    void dump(int fd);
    std::string dumpToString();

    // List models in Ollama format
    std::string listModels() const;

    // Helpers for Proto conversion
    std::vector<std::string> getRegisteredModelNames() const;
    std::vector<std::string> getRunningModelNames() const;
    Json::Value getModelConfig(const std::string& name) const;

    // Set callback for external communication
    void setCallback(RknnCallback callback);

    bool getModelBasicInfo(const std::string& name, rockchip::modelmanager::ModelBasicInfo* basicInfo) const;

private:
    // Helper to construct JSON config
    std::string createModelConfig(const RegisteredModelInfo& info, int port, bool debug = false);

    // Helper to open model files from disk (fallback)
    bool openModelFiles(const std::string& modelName, std::map<std::string, int>& outFiles);

    // Recursively replace FD placeholders in JSON with actual FD values or file paths
    void patchFdsInJson(Json::Value& value, const std::map<int, std::string>& indexToValue);

    mutable std::mutex mMutex;
    std::string mCurrentModelName;
    RknnCallback mCallback;

    std::map<std::string, RegisteredModelInfo> mRegisteredModels;
};
