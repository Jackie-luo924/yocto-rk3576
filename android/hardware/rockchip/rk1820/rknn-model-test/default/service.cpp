#include "RknnModelTest.h"
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

using aidl::rockchip::aidl::rknnmodeltest::impl::RknnModelTest;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    auto service = ndk::SharedRefBase::make<RknnModelTest>();

    const std::string instance = std::string() + RknnModelTest::descriptor + "/default";
    binder_status_t status = AServiceManager_addService(service->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK);
    
    // Log successful registration
    LOG(INFO) << "RknnModelTest HAL service registered: " << instance;

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE; // should not reach here
}
