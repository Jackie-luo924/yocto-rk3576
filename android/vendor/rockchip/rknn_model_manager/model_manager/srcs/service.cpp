#include <android-base/logging.h>

#include "RknnModelMessageHandler.h"
#include <ServiceManager.h>
#include <memory>
#include <thread>

using aidl::rockchip::hardware::generic::transport::ServiceManager;

int main() {
    LOG(INFO) << "RKNN Model service is starting.";

    // 启动 Binder Service
    auto handler = std::make_shared<RknnModelMessageHandler>();
    ServiceManager::startService(6, handler, "rknn_model");

    return EXIT_FAILURE; // Should not reach
}
