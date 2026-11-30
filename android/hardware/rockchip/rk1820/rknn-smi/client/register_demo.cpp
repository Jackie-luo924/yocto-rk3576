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

#include "RknnSmiClient.h"
#include <aidl/rockchip/aidl/rknnsmi/RknnSmiCmd.h>
#include <android/binder_process.h>
#include <log/log.h>
#include <iostream>
#include <thread>
#include <chrono>

using namespace aidl::rockchip::aidl::rknnsmi;

int main() {
    // Initialize binder process
    ABinderProcess_startThreadPool();
    
    std::cout << "=== RKNN-SMI Register Demo ===" << std::endl;
    
    // Create client
    AsyncRknnSmiClient client;
    
    // Connect to service
    if (!client.connect()) {
        std::cerr << "Failed to connect to RKNN-SMI service" << std::endl;
        return -1;
    }
    std::cout << "Connected to RKNN-SMI service" << std::endl;
    int32_t tempTaskId = -1;
    int32_t cpuTaskId = -1;
    int32_t repeatInfoTaskId = -1;
    // Define CPU info callback
    auto cpuCallback = [&cpuTaskId](const RknnSmiResponse& response) {
        std::cout << "[CPU] Status: " << response.status 
                  << ", Freq: " << response.intValue << " MHz"
                  << ", Info: " << response.strData << std::endl;
        cpuTaskId = response.task_id;
        std::cout << "[CPU] Task ID: " << cpuTaskId << std::endl;
    };
    
    // Define temperature info callback
    auto tempCallback = [&tempTaskId](const RknnSmiResponse& response) {
        std::cout << "[TEMP] Status: " << response.status 
                  << ", Temp: " << (response.intValue / 1000.0) << "°C" << std::endl;
        tempTaskId = response.task_id;
        std::cout << "[TEMP] Task ID: " << tempTaskId << std::endl;
    };
    
    // Define REPEAT_INFO callback
    auto repeatInfoCallback = [&repeatInfoTaskId](const RknnSmiResponse& response) {
        std::cout << "[REPEAT_INFO] Status: " << response.status << std::endl;
        std::cout << "[REPEAT_INFO] Composite System Info: " << response.strData << std::endl;
        repeatInfoTaskId = response.task_id;
        std::cout << "[REPEAT_INFO] Task ID: " << repeatInfoTaskId << std::endl;
    };

    // Create CPU info request
    RknnSmiRequest cpuRequest;
    cpuRequest.deviceId = 0;
    cpuRequest.chipId = 0;
    cpuRequest.cmd = RknnSmiCmd::CMD_GET_CPU_INFO;
    cpuRequest.intValue = 0;
    cpuRequest.dataSize = 0;

    // Create temperature info request
    RknnSmiRequest tempRequest;
    tempRequest.deviceId = 0;
    tempRequest.chipId = 0;
    tempRequest.cmd = RknnSmiCmd::CMD_GET_CHIP_TEMPERATURE;
    tempRequest.intValue = 0;
    tempRequest.dataSize = 0;

    // Create REPEAT_INFO request
    RknnSmiRequest repeatInfoRequest;
    repeatInfoRequest.deviceId = 0;
    repeatInfoRequest.chipId = 0;
    repeatInfoRequest.cmd = RknnSmiCmd::CMD_REPEAT_INFO;
    repeatInfoRequest.intValue = 0;
    repeatInfoRequest.dataSize = 0;

    std::cout << "\n=== Register Periodic Tasks ===" << std::endl;
    
    // Register CPU info periodic task (every 1 seconds)
    client.registerTask(cpuRequest, cpuCallback, 1);
    
    // Register temperature info periodic task (every 2 seconds)
    client.registerTask(tempRequest, tempCallback, 2);

    // Register REPEAT_INFO composite task (every 3 seconds)
    client.registerTask(repeatInfoRequest, repeatInfoCallback, 3);
      
    std::this_thread::sleep_for(std::chrono::seconds(10));
    
    std::cout << "\n=== Demo Complete ===" << std::endl;
    
    // Optional: Manual test for single task unregistration
    std::cout << "\n=== Test Manual Register and Unregister ===" << std::endl;
    
    if (repeatInfoTaskId > 0) {
        std::cout << "Unregistering REPEAT_INFO task with ID: " << repeatInfoTaskId << std::endl;
        client.unregisterTask(repeatInfoTaskId);
    }
    if (tempTaskId > 0) {
        std::cout << "Unregistering temp task with ID: " << tempTaskId << std::endl;
        client.unregisterTask(tempTaskId);
    }
    if (cpuTaskId > 0) {
        std::cout << "Unregistering CPU task with ID: " << cpuTaskId << std::endl;
        client.unregisterTask(cpuTaskId);
    }

    std::cout << "\n=== Demo Finished ===" << std::endl;
    return 0;
}
