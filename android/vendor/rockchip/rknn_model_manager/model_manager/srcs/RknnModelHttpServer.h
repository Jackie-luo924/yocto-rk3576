#pragma once

#include <string>
#include <thread>
#include <mutex>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <functional>

#include "rkllm3-server.h"
#include "RknnModelManager.h"
#include "RknnModelHttpDebug.h"

#define SERVER_START_TIMEOUT_SECONDS 120

class RknnModelHttpServer {
public:
    RknnModelHttpServer(std::shared_ptr<RknnModelManager> modelManager);
    ~RknnModelHttpServer();

    // 启动 HTTP Server
    void start(int port);

    // 停止 HTTP Server
    void stop();

    // 直接尝试加载/切换模型（可用于 HAL 下发 START）
    bool startModel(const std::string& modelName);

    // 停止模型
    bool stopModel(const std::string& modelName);

    // 设置客户端信息回调
    void setClientInfoCallback(std::function<std::string()> callback);

private:
    // Server 主循环
    void serverLoop();

    // 处理单个客户端连接
    void handleClient(int client_fd);

    // 处理调试接口，返回 true 表示请求已处理
    bool handleDebugRequest(int client_fd, const std::string& requestHeader,
                            const std::string& requestBody);

    // 检查并加载模型
    // 返回 true 表示模型已就绪（无需切换或切换成功），false 表示失败
    bool ensureModelLoaded(const std::string& modelName, bool needCheckAllow);

    // 从请求体中解析模型名称
    std::string parseModelName(const std::string& requestBody);

    // 转发请求到 rkllm3-server
    void proxyRequest(int client_fd, const std::string& requestData,
                      const std::string& requestHeader,
                      const std::string& requestBody,
                      const std::string& modelName);

    // 简单的 HTTP 响应发送辅助函数
    void sendErrorResponse(int client_fd, int status, const std::string& message);

    // RKLLM Server 线程函数
    void rkllmServerThread(std::string config);

    // 内部变量
    int mServerSocket;
    int mPort;
    std::atomic<bool> mRunning;
    std::thread mServerThread;

    // 模型管理器
    std::shared_ptr<RknnModelManager> mModelManager;
    std::mutex mModelMutex; // 保护模型切换操作

    // RKLLM Server 管理
    std::thread mRkllmThread;

    // 同步机制：等待 Server 启动完成
    std::mutex mServerStateMutex;
    std::condition_variable mServerStateCv;
    ServerStatus mServerStatus;

    // rkllm3-server 配置
    const int mTargetPort = 8080; // 假设 rkllm3-server 监听 8080

    // 客户端信息回调
    std::function<std::string()> mClientInfoCallback;
    std::unique_ptr<RknnModelHttpDebug> mDebugHandler;

    // 回调函数需要访问私有成员
    friend void rkllm_status_callback(void* userdata, ServerStatus status);
};
