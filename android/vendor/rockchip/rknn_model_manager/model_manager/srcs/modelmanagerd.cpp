#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "RknnModelHttpServer.h"
#include "RknnModelManager.h"
#include "RknnModelWorkerTransport.h"

int main() {
    LOG(INFO) << "modelmanagerd is starting.";

    // Configure thread pool size
    ABinderProcess_setThreadPoolMaxThreadCount(8);
    ABinderProcess_startThreadPool();

    // 1. Initialize Model Manager
    auto modelManager = std::make_shared<RknnModelManager>();

    // 2. Initialize and Start HTTP Server
    auto httpServer = std::make_shared<RknnModelHttpServer>(modelManager);
    httpServer->start(11434);
    LOG(INFO) << "HTTP Server started on port 11434";

    // 3. Worker 侧 Transport 处理
    RknnModelWorkerTransport workerTransport(modelManager, httpServer);
    workerTransport.run();

    return 0;
}
