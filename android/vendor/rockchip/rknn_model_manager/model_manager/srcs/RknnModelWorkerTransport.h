/**
 * 负责与 HAL 侧传输通道的连接与消息收发。
 * 将原来 main 中的循环拆到独立类，便于复用与测试。
 */
#ifndef RKNN_MODEL_WORKER_TRANSPORT_H
#define RKNN_MODEL_WORKER_TRANSPORT_H

#include <memory>

#include <TransportClient.h>

#include "RknnModelManager.h"
#include "RknnModelMessageHandler.h"

#include <mutex>
#include <condition_variable>
#include <atomic>
#include <map>
#include <set>
#include <chrono>

class RknnModelHttpServer;

#define COMMAND_UNKNOWN -1
#define COMMAND_INIT 0
#define COMMAND_START 1
#define COMMAND_STOP 2
#define COMMAND_QUERY 3
#define COMMAND_REGISTER 4
#define COMMAND_LOW_MEM 5
#define COMMAND_LAST_USED 6
#define COMMAND_DUMP 7

#define DIRECTION_IN 0
#define DIRECTION_OUT 1

class RknnModelWorkerTransport {
public:
    RknnModelWorkerTransport(std::shared_ptr<RknnModelManager> modelManager,
                             std::shared_ptr<RknnModelHttpServer> httpServer);
    ~RknnModelWorkerTransport() = default;

    // 阻塞运行消息循环
    void run();

    // dump 客户端信息
    std::string dumpClientInfo() const;

private:
    bool connectToHal();
    bool registerAsWorker();
    void messageLoop();
    void handleMessage(aidl::rockchip::hardware::generic::transport::TransportMessage msg);
    
    aidl::rockchip::hardware::generic::transport::TransportMessage handleRegisterModel(
        aidl::rockchip::hardware::generic::transport::TransportMessage& msg,
        const uint8_t* data,
        size_t size);
        
    aidl::rockchip::hardware::generic::transport::TransportMessage handleQuery(
        const uint8_t* data,
        size_t size);
        
    bool handleStart(
        const uint8_t* data,
        size_t size,
        aidl::rockchip::hardware::generic::transport::TransportMessage& response);
        
    bool handleStop(
        const uint8_t* data,
        size_t size,
        aidl::rockchip::hardware::generic::transport::TransportMessage& response);

    bool onRknnEvent(RknnEvent event, const std::string& modelName);

private:
    std::shared_ptr<RknnModelManager> mModelManager;
    std::shared_ptr<aidl::rockchip::hardware::generic::transport::TransportClient> mClient;
    std::shared_ptr<RknnModelHttpServer> mHttpServer;

    std::mutex mInitMutex;
    std::condition_variable mInitCv;
    bool mWaitingForStart{false};
    bool mStartReceived{false};
    std::string mPendingModelName;
    std::mutex mHandlingStartMutex;
    std::string mHandlingStartModel;
    bool mStartAllowed{false};
    
    std::map<std::string, std::chrono::steady_clock::time_point> mLastUsedReportTime;

    // 客户端 sessionId 管理
    long mOwnSessionId{-1};
    std::set<long> mOtherClientSessionIds;
    std::mutex mSessionMutex;

    void handleClientConnected(const uint8_t* data, size_t size);
    void handleClientDisconnected(const uint8_t* data, size_t size);
    bool hasOtherClients() const;
};

#endif // RKNN_MODEL_WORKER_TRANSPORT_H
