#include "ServiceManager.h"
#include "Transport.h"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android-base/logging.h>

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

void ServiceManager::startService(int maxThreadCount, std::shared_ptr<IMessageHandler> handler, const std::string& instanceName) {
    ABinderProcess_setThreadPoolMaxThreadCount(maxThreadCount);
    
    auto transport = ndk::SharedRefBase::make<Transport>(handler);

    const std::string instance = std::string() + Transport::descriptor + "/" + instanceName;
    
    LOG(INFO) << "Registering service " << instance;
    binder_status_t status = AServiceManager_addService(transport->asBinder().get(), instance.c_str());
    CHECK(status == STATUS_OK);

    ABinderProcess_joinThreadPool();
}

}  // namespace transport
}  // namespace generic
}  // namespace hardware
}  // namespace rockchip
}  // namespace aidl