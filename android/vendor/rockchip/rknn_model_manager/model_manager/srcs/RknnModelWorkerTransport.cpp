/**
 * 负责 worker 端的 HAL 通信，提供连接、注册和消息循环。
 */
#include "RknnModelWorkerTransport.h"
#include "RknnModelHttpServer.h"


#include <unistd.h>
#include <log/log.h>
#include <cstring>
#include <chrono>
#include <json/json.h>
#include <string>
#include <utility>
#include <vector>

#include <model_manager.pb.h>

using namespace aidl::rockchip::hardware::generic::transport;
using namespace rockchip::modelmanager;

namespace {

Json::Value llmConfigToJson(const LLMConfig& config) {
    Json::Value json;
    bool visionModel = !config.model2().empty() && !config.weight2().empty();
    if (!config.alias().empty()) json["alias"] = config.alias();
    if (!config.model().empty()) json["model"] = config.model();
    if (!config.weight().empty()) json["weight"] = config.weight();
    if (!config.model2().empty()) json["model2"] = config.model2();
    if (!config.weight2().empty()) json["weight2"] = config.weight2();
    if (!config.model3().empty()) json["model3"] = config.model3();
    if (!config.weight3().empty()) json["weight3"] = config.weight3();
    if (!config.vocab().empty()) json["vocab"] = config.vocab();
    if (!config.embed().empty()) json["embed"] = config.embed();
    if (!config.mel_filter().empty()) json["mel-filter"] = config.mel_filter();
    
    if (config.ctx_size() > 0) json["ctx-size"] = config.ctx_size();
    if (config.predict() > 0) json["predict"] = config.predict();
    if (config.temp() > 0) json["temp"] = config.temp();
    if (config.top_k() > 0) json["top-k"] = config.top_k();
    if (config.top_p() > 0) json["top-p"] = config.top_p();
    if (config.repeat_penalty() > 0) json["repeat-penalty"] = config.repeat_penalty();
    if (config.presence_penalty() > 0) json["presence-penalty"] = config.presence_penalty();
    if (config.frequency_penalty() > 0) json["frequency-penalty"] = config.frequency_penalty();
    
    if (!config.img_start().empty()) json["img-start"] = config.img_start();
    if (!config.img_end().empty()) json["img-end"] = config.img_end();
    if (!config.img_content().empty()) json["img-content"] = config.img_content();
    if (!config.audio_start().empty()) json["audio-start"] = config.audio_start();
    if (!config.audio_end().empty()) json["audio-end"] = config.audio_end();
    if (!config.audio_content().empty()) json["audio-content"] = config.audio_content();
    
    json["qwenvl"] = config.qwenvl();
    if (!config.chat_template_file().empty()) json["chat-template-file"] = config.chat_template_file();
    if (visionModel) {
        if (config.img_width() > 0) {
            json["img-width"] = config.img_width();
        } else {
            //json["img-width"] = 384;
        }
        if (config.img_height() > 0) {
            json["img-height"] = config.img_height();
        } else {
            //json["img-height"] = 384;
        }
    }
    if (config.embedding()) json["embedding"] = config.embedding();
    
    return json;
}

Json::Value modelConfigToJson(const ModelConfig& config) {
    Json::Value json;
    if (!config.host().empty()) json["host"] = config.host();
    if (config.port() > 0) json["port"] = config.port();
    if (config.timeout() > 0) json["timeout"] = config.timeout();
    
    Json::Value models;
    for (auto& entry : config.models()) {
        models[entry.first] = llmConfigToJson(entry.second);
    }
    json["models"] = models;
    return json;
}

void serializeResponse(TransportMessage& response, const google::protobuf::MessageLite& pbMsg) {
    size_t size = pbMsg.ByteSizeLong();
    response.data.resize(size);
    pbMsg.SerializeToArray(response.data.data(), static_cast<int>(size));
}

} // namespace

RknnModelWorkerTransport::RknnModelWorkerTransport(std::shared_ptr<RknnModelManager> modelManager,
                                                   std::shared_ptr<RknnModelHttpServer> httpServer)
    : mModelManager(std::move(modelManager)),
      mClient(std::make_shared<TransportClient>()),
      mHttpServer(std::move(httpServer)) {
    // 注册回调
    mModelManager->setCallback([this](RknnEvent event, const std::string& modelName) {
        return this->onRknnEvent(event, modelName);
    });

    // 设置客户端信息回调
    if (mHttpServer) {
        mHttpServer->setClientInfoCallback([this]() {
            return this->dumpClientInfo();
        });
    }
}

void RknnModelWorkerTransport::run() {
    if (!connectToHal()) {
        ALOGE("Failed to connect to rknn_model HAL, exit.");
        return;
    }

    if (!registerAsWorker()) {
        ALOGE("Failed to register worker to HAL.");
        return;
    }

    messageLoop();
}

bool RknnModelWorkerTransport::connectToHal() {
    while (true) {
        if (mClient->connect("rknn_model")) {
            ALOGI("Connected to rknn_model HAL");
            return true;
        }
        ALOGW("Failed to connect to rknn_model HAL, retrying...");
        sleep(2);
    }
}

bool RknnModelWorkerTransport::registerAsWorker() {
    TransportMessage regMsg;
    regMsg.command = COMMAND_REGISTER_WORKER;
    mClient->sendMessage(regMsg);
    return true;
}

void RknnModelWorkerTransport::messageLoop() {
    ALOGI("Entering message loop...");
    while (true) {
        TransportMessage msg;
        if (mClient->receiveMessage(&msg)) {
            handleMessage(std::move(msg));
        } else {
            ALOGE("Receive failed or disconnected");
            sleep(1);
            // 可根据需要扩展重连逻辑
        }
    }
}

void RknnModelWorkerTransport::handleMessage(TransportMessage msg) {
    if (msg.data.empty()) {
        ALOGE("Received empty message");
        return;
    }

    const uint8_t* dataPtr = msg.data.data();
    size_t dataSize = msg.data.size();

    // 处理客户端连接/断开广播消息（允许空数据）
    switch (static_cast<int>(msg.command)) {
        case COMMAND_CLIENT_CONNECTED:
            handleClientConnected(dataPtr, dataSize);
            return;
        case COMMAND_CLIENT_DISCONNECTED:
            handleClientDisconnected(dataPtr, dataSize);
            return;
        default:
            break;
    }

    bool needResponse = false;

    TransportMessage response;

    switch (static_cast<int>(msg.command)) {
        case COMMAND_REGISTER:
            response = handleRegisterModel(msg, dataPtr, dataSize);
            needResponse = true;
            break;
        case COMMAND_QUERY:
            response = handleQuery(dataPtr, dataSize);
            needResponse = true;
            break;
        case COMMAND_START:
            needResponse = !handleStart(dataPtr, dataSize, response);
            break;
        case COMMAND_STOP:
            needResponse = !handleStop(dataPtr, dataSize, response);
            break;
        default:
            ALOGW("Unknown command in worker: %d", static_cast<int>(msg.command));
            CommonResponse resp;
            resp.set_code(9000); // Unknown
            resp.set_message("Unknown command");
            serializeResponse(response, resp);
            needResponse = true;
            break;
    }

    if (needResponse && !response.data.empty()) {
        response.direction = static_cast<int8_t>(DIRECTION_OUT);
        response.command = static_cast<int8_t>(msg.command);
        mClient->sendMessage(response);
    }
}

TransportMessage RknnModelWorkerTransport::handleRegisterModel(
    TransportMessage& msg, const uint8_t* data, size_t size) {
    TransportMessage response;

    RegisterRequest req;
    CommonResponse resp;

    if (req.ParseFromArray(data, size)) {
        Json::Value jsonConfig = modelConfigToJson(req.model_config());
        if (mModelManager->registerModel(jsonConfig, msg.getFds(), resp.mutable_basic_info())) {
            resp.set_code(0);
            resp.set_message("Success");
        } else {
            resp.set_code(1001);
            resp.set_message("Failed to register model");
        }
    } else {
        resp.set_code(1001);
        resp.set_message("Invalid protobuf data");
    }

    serializeResponse(response, resp);
    return response;
}

TransportMessage RknnModelWorkerTransport::handleQuery(const uint8_t* data, size_t size) {
    TransportMessage response;

    QueryRequest req;
    QueryResponse resp;

    if (req.ParseFromArray(data, size)) {
        resp.set_code(0);
        resp.set_message("Success");
        QueryResult* result = resp.mutable_result();

        QueryRequest::QueryType queryType = req.type();
        bool includeRegistered = queryType == QueryRequest::QUERY_ALL ||
                                 queryType == QueryRequest::QUERY_REGISTERED;
        bool includeRunning = queryType == QueryRequest::QUERY_ALL ||
                              queryType == QueryRequest::QUERY_RUNNING;

        if (includeRegistered) {
            auto registeredNames = mModelManager->getRegisteredModelNames();
            for (const auto& name : registeredNames) {
                ModelBasicInfo* info = result->add_registered_models();
                info->set_name(name);
                
                // Try to extract alias from stored config
                Json::Value config = mModelManager->getModelConfig(name);
                if (config.isMember("models") && config["models"].isMember(name)) {
                    Json::Value model = config["models"][name];
                    if (model.isMember("alias")) {
                        info->set_alias(model["alias"].asString());
                    }
                }
            }
        }

        if (includeRunning) {
            auto runningNames = mModelManager->getRunningModelNames();
            for (const auto& name : runningNames) {
                ModelInfo* info = result->add_running_models();
                info->mutable_basic_info()->set_name(name);
                info->set_device("rk1820"); // Placeholder
            }
        }
    } else {
        resp.set_code(1001);
        resp.set_message("Invalid protobuf data");
    }

    serializeResponse(response, resp);
    return response;
}

bool RknnModelWorkerTransport::handleStart(const uint8_t* data, size_t size, TransportMessage& response) {
    StartRequest req;
    CommonResponse resp;

    if (!req.ParseFromArray(data, size)) {
        resp.set_code(1001);
        resp.set_message("Invalid protobuf data");
        serializeResponse(response, resp);
        return false;
    }

    std::string modelName = req.model_info().basic_info().name();
    bool allow = req.allow();

    // Set target device ID for the model
    std::string targetDeviceId = req.model_info().device();
    if (!mModelManager->assignTargetDeviceIdToModel(modelName, targetDeviceId)) {
        ALOGW("Failed to assign target device ID to model: %s, use default NN Card.", modelName.c_str());
    }

    bool handledHandshake = false;
    {
        ALOGV("Judje if need handshake, model: %s, mWaitingForStart: %d", modelName.c_str(), mWaitingForStart);
        std::lock_guard<std::mutex> lock(mInitMutex);
        if (mWaitingForStart) {
            ALOGD("Handshake with model: %s", modelName.c_str());
            handledHandshake = true;
            if (!modelName.empty() && modelName != mPendingModelName) {
                resp.set_code(1002);
                resp.set_message("Model name mismatch");
            } else {
                // 将 allow 结果反馈给等待中的 INIT 流程
                mStartAllowed = allow;
                mStartReceived = true;
                mInitCv.notify_all();
                ALOGD("Handshake with model: %s, notify all", modelName.c_str());
                return true;
            }
        }
    }

    if (!handledHandshake) {
        ALOGD("No-handshake start process, model: %s", modelName.c_str());
        if (modelName.empty()) {
            resp.set_code(1001);
            resp.set_message("Model name required");
        } else if (!allow) {
            resp.set_code(1003);
            resp.set_message("Start not allowed");
        } else if (!mHttpServer) {
            resp.set_code(1004);
            resp.set_message("HTTP server unavailable");
        } else {
            // 管理端主动发起 START：直接尝试加载/启动模型
            bool started = false;
            bool found = false;
            auto registeredNames = mModelManager->getRegisteredModelNames();
            for (const auto& name : registeredNames) {
                if (name == modelName) {
                    {
                        std::lock_guard<std::mutex> lock(mHandlingStartMutex);
                        mHandlingStartModel = modelName;
                    }
                    started = mHttpServer->startModel(name);
                    found = true;
                    if (!started) {
                        std::lock_guard<std::mutex> lock(mHandlingStartMutex);
                        mHandlingStartModel.clear();
                    }
                    break;
                }
            }

            if (!found) {
                resp.set_code(1006);
                resp.set_message("Model not registered: " + modelName);
            } else if (!started) {
                resp.set_code(1005);
                resp.set_message("Failed to start model: " + modelName);
            } else {
                return true;
            }
        }
    }

    resp.mutable_basic_info()->set_name(modelName);
    serializeResponse(response, resp);
    return false;
}

bool RknnModelWorkerTransport::handleStop(const uint8_t* data, size_t size, TransportMessage& response) {

    StopRequest req;
    CommonResponse resp;

    if (!req.ParseFromArray(data, size)) {
        resp.set_code(1001);
        resp.set_message("Invalid protobuf data");
        serializeResponse(response, resp);
        return false;
    }

    std::string modelName = req.basic_info().name();
    ALOGD("handleStop, modelName: %s", modelName.c_str());
    if (mModelManager->getModelBasicInfo(modelName, resp.mutable_basic_info())) {
        bool stopped = mHttpServer->stopModel(modelName);
        if (!stopped) {
            resp.set_code(1002);
            resp.set_message("Failed to stop model");
        } else {
            return true;
        }
    } else {
        ALOGE("Model not found, modelName: %s", modelName.c_str());
        resp.set_code(1001);
        resp.set_message("Model not found");
    }

    resp.mutable_basic_info()->set_name(modelName);
    serializeResponse(response, resp);
    return false;
}

void RknnModelWorkerTransport::handleClientConnected(const uint8_t* data, size_t size) {
    if (size < sizeof(long)) {
        ALOGW("Invalid COMMAND_CLIENT_CONNECTED message size");
        return;
    }

    long sessionId;
    memcpy(&sessionId, data, sizeof(long));
    ALOGI("Received COMMAND_CLIENT_CONNECTED, sessionId: %ld", sessionId);

    std::lock_guard<std::mutex> lock(mSessionMutex);

    // 第一次收到时，认为是自己的 sessionId
    if (mOwnSessionId < 0) {
        mOwnSessionId = sessionId;
        ALOGI("Set own sessionId: %ld", mOwnSessionId);
    } else if (sessionId != mOwnSessionId) {
        mOtherClientSessionIds.insert(sessionId);
        ALOGI("Added other client sessionId: %ld, total other clients: %zu",
              sessionId, mOtherClientSessionIds.size());
    }
}

void RknnModelWorkerTransport::handleClientDisconnected(const uint8_t* data, size_t size) {
    if (size < sizeof(long)) {
        ALOGW("Invalid COMMAND_CLIENT_DISCONNECTED message size");
        return;
    }

    long sessionId;
    memcpy(&sessionId, data, sizeof(long));
    ALOGI("Received COMMAND_CLIENT_DISCONNECTED, sessionId: %ld", sessionId);

    std::lock_guard<std::mutex> lock(mSessionMutex);

    if (sessionId != mOwnSessionId) {
        mOtherClientSessionIds.erase(sessionId);
        ALOGI("Removed other client sessionId: %ld, remaining other clients: %zu",
              sessionId, mOtherClientSessionIds.size());
    }
}

bool RknnModelWorkerTransport::hasOtherClients() const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(mSessionMutex));
    return !mOtherClientSessionIds.empty();
}

std::string RknnModelWorkerTransport::dumpClientInfo() const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(mSessionMutex));
    std::string result = "=== Client Info ===\n";
    result += "Own SessionId: " + std::to_string(mOwnSessionId) + "\n";
    result += "Other Clients (" + std::to_string(mOtherClientSessionIds.size()) + "):\n";
    for (const auto& sessionId : mOtherClientSessionIds) {
        result += "  - SessionId: " + std::to_string(sessionId) + "\n";
    }
    return result;
}

bool RknnModelWorkerTransport::onRknnEvent(RknnEvent event, const std::string& modelName) {
    // 检查是否有其他客户端连接，如果没有则 bypass 相关事件
    if (!hasOtherClients()) {
        if (event == RknnEvent::CHECK_LOAD_MODEL ||
            event == RknnEvent::NOTIFY_LAST_REQUESTED ||
            event == RknnEvent::NOTIFY_LOAD_SUCCESS ||
            event == RknnEvent::NOTIFY_LOAD_FAILED) {
            ALOGW("No other clients connected, bypassing event: %d for model: %s",
                  static_cast<int>(event), modelName.c_str());
            // CHECK_LOAD_MODEL 需要返回 true 以允许继续加载
            return (event == RknnEvent::CHECK_LOAD_MODEL);
        }
    }

    if (event == RknnEvent::CHECK_LOAD_MODEL) {
        // 如果是从 handleStart 触发的，且模型名匹配，则直接允许一次
        {
            std::lock_guard<std::mutex> lock(mHandlingStartMutex);
            if (!mHandlingStartModel.empty() && mHandlingStartModel == modelName) {
                mHandlingStartModel.clear();
                return true;
            }
        }

        ALOGD("Sending COMMAND_INIT for model: %s", modelName.c_str());

        // 构造 InitRequest
        InitRequest req;
        ModelInfo* modelInfo = req.mutable_model_info();
        modelInfo->mutable_basic_info()->set_name(modelName);
        // 尝试补充其他信息
        Json::Value config = mModelManager->getModelConfig(modelName);
        if (config.isMember("models") && config["models"].isMember(modelName)) {
             Json::Value model = config["models"][modelName];
             if (model.isMember("alias")) {
                 modelInfo->mutable_basic_info()->set_alias(model["alias"].asString());
             }
        }

        // 设置超时
        req.set_timeout(30000);

        // 发送消息
        TransportMessage msg;
        msg.command = COMMAND_INIT;
        serializeResponse(msg, req);
        mClient->sendMessage(msg);

        // 等待 Start 命令
        std::unique_lock<std::mutex> lock(mInitMutex);
        mWaitingForStart = true;
        mPendingModelName = modelName;
        mStartReceived = false;
        mStartAllowed = false;

        ALOGD("Waiting for COMMAND_START...");
        bool result = mInitCv.wait_for(lock, std::chrono::milliseconds(30000), [this] {
            return mStartReceived;
        });

        mWaitingForStart = false;

        if (result) {
            if (mStartAllowed) {
                ALOGD("Received COMMAND_START (Allowed), proceeding.");
                return true;
            } else {
                ALOGW("Received COMMAND_START (Denied).");
                return false;
            }
        } else {
            ALOGE("Timed out waiting for COMMAND_START.");
            return false;
        }

    } else if (event == RknnEvent::NOTIFY_LAST_REQUESTED) {
        auto now = std::chrono::steady_clock::now();
        if (mLastUsedReportTime.find(modelName) != mLastUsedReportTime.end()) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - mLastUsedReportTime[modelName]).count();
            if (elapsed < 30) {
                // ALOGI("Skipping COMMAND_LAST_USED for model: %s (throttled)", modelName.c_str());
                return true;
            }
        }
        mLastUsedReportTime[modelName] = now;

        ALOGD("Sending COMMAND_LAST_USED for model: %s", modelName.c_str());

        LastUsedRequest req;
        ModelInfo* modelInfo = req.mutable_model_info();
        modelInfo->mutable_basic_info()->set_name(modelName);

        // 设置最后使用时间戳 (毫秒)
        auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        modelInfo->set_timestamp_last_used(nowMs);

        TransportMessage msg;
        msg.command = COMMAND_LAST_USED;
        serializeResponse(msg, req);
        mClient->sendMessage(msg);
        return true;
    } else if (event == RknnEvent::NOTIFY_LOAD_SUCCESS) {
        ALOGD("Sending COMMAND_LOAD_SUCCESS for model: %s", modelName.c_str());
        TransportMessage response;
        response.command = static_cast<int8_t>(COMMAND_START);
        CommonResponse resp;
        resp.set_code(0);
        resp.set_message("Success");
        mModelManager->getModelBasicInfo(modelName, resp.mutable_basic_info());
        serializeResponse(response, resp);
        mClient->sendMessage(response);
        return true;
    } else if (event == RknnEvent::NOTIFY_UNLOAD_COMPLETE) {
        ALOGD("Sending COMMAND_UNLOAD_COMPLETE for model: %s", modelName.c_str());
        TransportMessage response;
        response.command = static_cast<int8_t>(COMMAND_STOP);
        CommonResponse resp;
        resp.set_code(0);
        resp.set_message("Success");
        mModelManager->getModelBasicInfo(modelName, resp.mutable_basic_info());
        serializeResponse(response, resp);
        mClient->sendMessage(response);
        return true;
    } else if (event == RknnEvent::NOTIFY_LOAD_FAILED) {
        ALOGD("Sending COMMAND_LOAD_FAILED for model: %s", modelName.c_str());
        TransportMessage response;
        response.command = static_cast<int8_t>(COMMAND_START);
        CommonResponse resp;
        resp.set_code(1004);
        resp.set_message("Failed to load model");
        mModelManager->getModelBasicInfo(modelName, resp.mutable_basic_info());
        serializeResponse(response, resp);
        mClient->sendMessage(response);
        return true;
    }

    return true;
}
