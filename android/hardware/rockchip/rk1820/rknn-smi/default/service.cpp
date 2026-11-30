/*
 * Copyright 2025 Rockchip Electronics Co. LTD
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <signal.h>
#include <cstdlib>

#include "RknnSmi.h"

using ::aidl::rockchip::aidl::rknnsmi::impl::RknnSmi;

// Global variable for signal handling
static std::shared_ptr<RknnSmi> g_rknnsmi = nullptr;

// Signal handler function
void signalHandler(int signal) {
    LOG(INFO) << "Received signal " << signal << ", shutting down service";
    if (g_rknnsmi) {
        g_rknnsmi->requestShutdown();
    }
    exit(0);
}

int main() {
    // librknnsmi checks TMPDIR, TEMP, TMP in order for rknnsmi.lock location.
    // /data/local/tmp is shell_data_file and not accessible to vendor HAL.
    setenv("TMPDIR", "/data/vendor/rknnsmi", 1);
    setenv("TEMP", "/data/vendor/rknnsmi", 1);
    setenv("TMP", "/data/vendor/rknnsmi", 1);
    // Avoid librknnsmi probing /data/local/tmp for the mdns ETH config.
    setenv("RKNN3_NETWORK_SOCKET_FILE", "/data/vendor/rknnsmi/rk-mdns.ini", 1);

    // Set signal handling
    signal(SIGTERM, signalHandler);
    signal(SIGINT, signalHandler);
    
    // ABinderProcess_setThreadPoolMaxThreadCount(2);
    g_rknnsmi = ndk::SharedRefBase::make<RknnSmi>();
    // init 会以常驻方式拉起本服务：关闭 30s 空闲退出，否则进程每 31s 退出一次又被拉起
    g_rknnsmi->setIdleShutdownEnabled(false);

    // Service instance name - used for SELinux configuration
    const std::string instance = "default";
    
    // Register using NDK method
    // This allows the service to be called from both system and vendor
    const std::string serviceName = std::string() + RknnSmi::descriptor + "/" + instance;
    LOG(INFO) << "Registering service: " << serviceName;
    
    binder_status_t status = AServiceManager_addService(g_rknnsmi->asBinder().get(), serviceName.c_str());
    if (status != STATUS_OK) {
        LOG(ERROR) << "Failed to register RknnSmi AIDL service, status = " << status;
        return -1;
    }

    LOG(INFO) << "RknnSmi AIDL service started";
    
    // Join Binder thread pool
    ABinderProcess_joinThreadPool();
    
    LOG(INFO) << "RknnSmi AIDL service stopped";
    return 0;
}



