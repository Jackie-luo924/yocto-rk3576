#ifndef VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_SERVICEMANAGER_H_
#define VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_SERVICEMANAGER_H_

#include <memory>
#include <string>
#include "IMessageHandler.h"

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

class ServiceManager {
public:
    static void startService(int maxThreadCount, std::shared_ptr<IMessageHandler> handler, const std::string& instanceName = "default");
};

}  // namespace transport
}  // namespace generic
}  // namespace hardware
}  // namespace rockchip
}  // namespace aidl
#endif  // VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_SERVICEMANAGER_H_
