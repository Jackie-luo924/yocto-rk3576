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
#include <iostream>
#include <chrono>
#include <thread>
#include <string>
#include <map>
#include <cstdlib>
#include "RknnSmiClient.h"

using namespace aidl::rockchip::aidl::rknnsmi;

void printResponse(const std::string& tag, const RknnSmiResponse& response) {
    std::cout << "[" << tag << "] Status: " << response.status 
              << ", intValue: " << response.intValue 
              << ", strData: " << response.strData << std::endl;
}

void printUsage(const char* progName) {
    std::cout << "Usage: " << progName << " [cmd_id] [device_id] [chip_id] [value]" << std::endl;
    std::cout << "  cmd_id: Command ID to execute (default: run all tests)" << std::endl;
    std::cout << "  device_id: Device ID (default: 0)" << std::endl;
    std::cout << "  chip_id: Chip ID (default: 0)" << std::endl;
    std::cout << "  value: Additional value for specific commands (e.g., frequency)" << std::endl;
    std::cout << std::endl;
    std::cout << "Available Commands:" << std::endl;
    std::cout << "  1  - CMD_GET_DEVICE_LIST" << std::endl;
    std::cout << "  2  - CMD_GET_DEVICE_INFO" << std::endl;
    std::cout << "  3  - CMD_GET_CHIP_INFO" << std::endl;
    std::cout << "  4  - CMD_GET_CHIP_LIST" << std::endl;
    std::cout << "  5  - CMD_GET_CPU_INFO" << std::endl;
    std::cout << "  6  - CMD_GET_NPU_INFO" << std::endl;
    std::cout << "  7  - CMD_GET_MEMORY_INFO" << std::endl;
    std::cout << "  8  - CMD_GET_CHIP_TEMPERATURE" << std::endl;
    std::cout << "  9  - CMD_GET_DEVICE_TEMPERATURE" << std::endl;
    std::cout << "  10 - CMD_GET_DEVICE_POWER" << std::endl;
    std::cout << "  11 - CMD_GET_DEVICE_VOLTAGE" << std::endl;
    std::cout << "  12 - CMD_GET_CHIP_HEALTH" << std::endl;
    std::cout << "  13 - CMD_GET_SYSTEM_TIME" << std::endl;
    std::cout << "  14 - CMD_GET_FAN_INFO" << std::endl;
    std::cout << "  15 - CMD_GET_PCIE_INFO" << std::endl;
    std::cout << "  16 - CMD_GET_PCIE_ERR_EVENT_COUNT" << std::endl;
    std::cout << "  17 - CMD_GET_RESET_REASON" << std::endl;
    std::cout << "  18 - CMD_GET_WORK_MODE" << std::endl;
    std::cout << "  19 - CMD_SET_CPU_FREQ (requires freq value)" << std::endl;
    std::cout << "  20 - CMD_SET_NPU_FREQ (requires freq value)" << std::endl;
    std::cout << "  21 - CMD_SET_WORK_MODE (requires mode value)" << std::endl;
    std::cout << "  22 - CMD_SET_LOG_LEVEL (requires level value)" << std::endl;
    std::cout << "  23 - CMD_RESET_DEVICE" << std::endl;
    std::cout << "  24 - CMD_HW_RESET_DEVICE" << std::endl;
    std::cout << "  25 - CMD_GET_VERSION" << std::endl;
    std::cout << "  26 - CMD_COLLECT_LOG (requires log_type value, saves to /sdcard)" << std::endl;
    std::cout << "  27 - CMD_REPEAT_INFO (composite command for all system info)" << std::endl;
    std::cout << "  28 - CMD_GET_PREFILL_MODE" << std::endl;
    std::cout << "  29 - CMD_SET_PREFILL_MODE (requires mode value)" << std::endl;
    std::cout << "  30 - CMD_SUSPEND_DEVICE" << std::endl;
    std::cout << "  31 - CMD_WAKEUP_DEVICE" << std::endl;
    std::cout << std::endl;
    std::cout << "Examples:" << std::endl;
    std::cout << "  " << progName << "           # Run all tests" << std::endl;
    std::cout << "  " << progName << " 5         # Get CPU info for device 0, chip 0" << std::endl;
    std::cout << "  " << progName << " 8 0 1     # Get chip temperature for device 0, chip 1" << std::endl;
    std::cout << "  " << progName << " 19 0 0 1800  # Set CPU frequency to 1800MHz" << std::endl;
    std::cout << "  " << progName << " 27 0 0     # Get composite system info for device 0, chip 0" << std::endl;
}

struct CmdInfo {
    RknnSmiCmd cmd;
    std::string name;
    std::string description;
};

std::map<int, CmdInfo> getCmdMap() {
    return {
        {1, {RknnSmiCmd::CMD_GET_DEVICE_LIST, "DEVICE_LIST", "Get device list"}},
        {2, {RknnSmiCmd::CMD_GET_DEVICE_INFO, "DEVICE_INFO", "Get device information"}},
        {3, {RknnSmiCmd::CMD_GET_CHIP_INFO, "CHIP_INFO", "Get chip information"}},
        {4, {RknnSmiCmd::CMD_GET_CHIP_LIST, "CHIP_LIST", "Get chip list"}},
        {5, {RknnSmiCmd::CMD_GET_CPU_INFO, "CPU_INFO", "Get CPU information"}},
        {6, {RknnSmiCmd::CMD_GET_NPU_INFO, "NPU_INFO", "Get NPU information"}},
        {7, {RknnSmiCmd::CMD_GET_MEMORY_INFO, "MEMORY_INFO", "Get memory information"}},
        {8, {RknnSmiCmd::CMD_GET_CHIP_TEMPERATURE, "CHIP_TEMPERATURE", "Get chip temperature"}},
        {9, {RknnSmiCmd::CMD_GET_DEVICE_TEMPERATURE, "DEVICE_TEMPERATURE", "Get device temperature"}},
        {10, {RknnSmiCmd::CMD_GET_DEVICE_POWER, "DEVICE_POWER", "Get device power"}},
        {11, {RknnSmiCmd::CMD_GET_DEVICE_VOLTAGE, "DEVICE_VOLTAGE", "Get device voltage"}},
        {12, {RknnSmiCmd::CMD_GET_CHIP_HEALTH, "CHIP_HEALTH", "Get chip health status"}},
        {13, {RknnSmiCmd::CMD_GET_SYSTEM_TIME, "SYSTEM_TIME", "Get system time"}},
        {14, {RknnSmiCmd::CMD_GET_FAN_INFO, "FAN_INFO", "Get fan information"}},
        {15, {RknnSmiCmd::CMD_GET_PCIE_INFO, "PCIE_INFO", "Get PCIe information"}},
        {16, {RknnSmiCmd::CMD_GET_PCIE_ERR_EVENT_COUNT, "PCIE_ERR_EVENT_COUNT", "Get PCIe error event count"}},
        {17, {RknnSmiCmd::CMD_GET_RESET_REASON, "RESET_REASON", "Get reset reason"}},
        {18, {RknnSmiCmd::CMD_GET_WORK_MODE, "WORK_MODE", "Get work mode"}},
        {19, {RknnSmiCmd::CMD_SET_CPU_FREQ, "SET_CPU_FREQ", "Set CPU frequency"}},
        {20, {RknnSmiCmd::CMD_SET_NPU_FREQ, "SET_NPU_FREQ", "Set NPU frequency"}},
        {21, {RknnSmiCmd::CMD_SET_WORK_MODE, "SET_WORK_MODE", "Set work mode"}},
        {22, {RknnSmiCmd::CMD_SET_LOG_LEVEL, "SET_LOG_LEVEL", "Set log level"}},
        {23, {RknnSmiCmd::CMD_RESET_DEVICE, "RESET_DEVICE", "Reset device"}},
        {24, {RknnSmiCmd::CMD_HW_RESET_DEVICE, "HW_RESET_DEVICE", "Hardware reset device"}},
        {25, {RknnSmiCmd::CMD_GET_VERSION, "VERSION", "Get version information"}},
        {26, {RknnSmiCmd::CMD_COLLECT_LOG, "COLLECT_LOG", "Collect log"}},
        {27, {RknnSmiCmd::CMD_REPEAT_INFO, "REPEAT_INFO", "Get composite system information"}},
        {28, {RknnSmiCmd::CMD_GET_PREFILL_MODE, "GET_PREFILL_MODE", "Get prefill mode"}},
        {29, {RknnSmiCmd::CMD_SET_PREFILL_MODE, "SET_PREFILL_MODE", "Set prefill mode"}},
        {30, {RknnSmiCmd::CMD_SUSPEND_DEVICE, "SUSPEND_DEVICE", "Suspend device"}},
        {31, {RknnSmiCmd::CMD_WAKEUP_DEVICE, "WAKEUP_DEVICE", "Wakeup device"}}
    };
}

bool executeCommand(AsyncRknnSmiClient& client, int cmdId, int deviceId, int chipId, int value = 0) {
    auto cmdMap = getCmdMap();
    auto it = cmdMap.find(cmdId);
    if (it == cmdMap.end()) {
        std::cerr << "Error: Invalid command ID " << cmdId << std::endl;
        return false;
    }
    
    const CmdInfo& cmdInfo = it->second;
    
    std::cout << "\n--- Executing: " << cmdInfo.description << " ---" << std::endl;
    
    RknnSmiRequest request;
    request.cmd = cmdInfo.cmd;
    request.deviceId = deviceId;
    request.chipId = chipId;
    
    // Handle commands that require additional values
    if (cmdId == 19 || cmdId == 20) {
        // Frequency setting commands
        if (value <= 0) {
            std::cout << "Enter frequency value (MHz): ";
            std::cin >> value;
        }
        request.intValue = value;
        std::cout << "Setting frequency to: " << value << " MHz" << std::endl;
    } else if (cmdId == 21) {
        // Work mode setting command
        if (value <= 0) {
            std::cout << "Enter work mode value: ";
            std::cin >> value;
        }
        request.intValue = value;
        std::cout << "Setting work mode to: " << value << std::endl;
    } else if (cmdId == 22) {
        // Log level setting command
        if (value <= 0) {
            std::cout << "Enter log level value: ";
            std::cin >> value;
        }
        request.intValue = value;
        std::cout << "Setting log level to: " << value << std::endl;
    } else if (cmdId == 26) {
        // Log collection command
        if (value <= 0) {
            std::cout << "Enter log type value (0=current, 1=last): ";
            std::cin >> value;
        }
        request.intValue = value;
        
        // 使用 sdcard 目录保存日志
        std::string logDir = "/sdcard";  // 使用 /sdcard 目录保存日志
        request.strParam = logDir;
        std::cout << "Collecting log with type: " << value << " to " << logDir << std::endl;
    } else if (cmdId == 29) {
        // Prefill mode setting command
        if (value <= 0) {
            std::cout << "Enter prefill mode value (0=OFF, 1=ON, 2=AUTO): ";
            std::cin >> value;
        }
        request.intValue = value;
        std::cout << "Setting prefill mode to: " << value << std::endl;
    }
    
    auto callback = [cmdInfo](const RknnSmiResponse& response) {
        printResponse(cmdInfo.name, response);
        
        // Provide specific interpretation for different commands
        if (response.status == IRknnSmi::STATUS_SUCCESS) {
            switch (static_cast<int>(cmdInfo.cmd)) {
                case static_cast<int>(RknnSmiCmd::CMD_GET_CPU_INFO):
                    std::cout << "CPU Info: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_NPU_INFO):
                    std::cout << "NPU Info: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_CHIP_TEMPERATURE):
                case static_cast<int>(RknnSmiCmd::CMD_GET_DEVICE_TEMPERATURE):
                    std::cout << "Temperature: " << (response.intValue / 1000.0) << "°C" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_DEVICE_POWER):
                    std::cout << "Power: " << (response.intValue / 1000.0) << " W" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_DEVICE_VOLTAGE):
                    std::cout << "Voltage: " << (response.intValue / 1000.0) << " V" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_DEVICE_LIST):
                    std::cout << "Device List: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_DEVICE_INFO):
                    std::cout << "Device Info: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_MEMORY_INFO):
                    std::cout << "Memory size: " << response.intValue << " MB" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_CHIP_HEALTH):
                    std::cout << "Chip health: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_SYSTEM_TIME):
                    std::cout << "System time: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_FAN_INFO):
                    std::cout << "Fan speed: " << response.intValue << " RPM" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_WORK_MODE):
                    std::cout << "Work mode: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_RESET_REASON):
                    std::cout << "Reset reason: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_PCIE_ERR_EVENT_COUNT):
                    std::cout << "PCIe Error Count: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_SET_CPU_FREQ):
                case static_cast<int>(RknnSmiCmd::CMD_SET_NPU_FREQ):
                    std::cout << "Frequency set successfully" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_SET_WORK_MODE):
                    std::cout << "Work mode set successfully" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_SET_LOG_LEVEL):
                    std::cout << "Log level set successfully" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_RESET_DEVICE):
                case static_cast<int>(RknnSmiCmd::CMD_HW_RESET_DEVICE):
                    std::cout << "Device reset successfully" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_COLLECT_LOG):
                    std::cout << "Log collection completed" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_REPEAT_INFO):
                    std::cout << "Composite System Info: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_GET_PREFILL_MODE):
                    std::cout << "Prefill mode: " << response.strData << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_SET_PREFILL_MODE):
                    std::cout << "Prefill mode set successfully" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_SUSPEND_DEVICE):
                    std::cout << "Device suspended successfully" << std::endl;
                    break;
                case static_cast<int>(RknnSmiCmd::CMD_WAKEUP_DEVICE):
                    std::cout << "Device wakeup successfully" << std::endl;
                    break;
            }
        }
    };
    
    if (client.runOnce(request, callback)) {
        std::cout << "Command sent successfully" << std::endl;
        return true;
    } else {
        std::cout << "Failed to send command" << std::endl;
        return false;
    }
}

int main(int argc, char* argv[]) {
    // Parse command line arguments
    int cmdId = 0;          // 0 means run all tests
    int deviceId = 0;       // default device
    int chipId = 0;         // default chip
    int value = 0;          // for commands that require additional values
    
    // Handle help request
    if (argc > 1 && (std::string(argv[1]) == "-h" || std::string(argv[1]) == "--help")) {
        printUsage(argv[0]);
        return 0;
    }
    
    // Parse arguments
    if (argc >= 2) {
        char* endPtr;
        cmdId = strtol(argv[1], &endPtr, 10);
        if (*endPtr != '\0' || cmdId < 0) {
            std::cerr << "Error: Invalid command ID '" << argv[1] << "'" << std::endl;
            printUsage(argv[0]);
            return -1;
        }
    }
    
    if (argc >= 3) {
        char* endPtr;
        deviceId = strtol(argv[2], &endPtr, 10);
        if (*endPtr != '\0' || deviceId < 0) {
            std::cerr << "Error: Invalid device ID '" << argv[2] << "'" << std::endl;
            return -1;
        }
    }
    
    if (argc >= 4) {
        char* endPtr;
        chipId = strtol(argv[3], &endPtr, 10);
        if (*endPtr != '\0' || chipId < 0) {
            std::cerr << "Error: Invalid chip ID '" << argv[3] << "'" << std::endl;
            return -1;
        }
    }
    
    if (argc >= 5) {
        char* endPtr;
        value = strtol(argv[4], &endPtr, 10);
        if (*endPtr != '\0' || value < 0) {
            std::cerr << "Error: Invalid value '" << argv[4] << "'" << std::endl;
            return -1;
        }
    }
    
    std::cout << "=== RKNN-SMI runOnce Test ===" << std::endl;
    std::cout << "Parameters: cmdId=" << cmdId << ", deviceId=" << deviceId 
              << ", chipId=" << chipId;
    if (value > 0) {
        std::cout << ", value=" << value;
    }
    std::cout << std::endl;
    
    ABinderProcess_startThreadPool();
    AsyncRknnSmiClient client;
    
    // Connect to service
    if (!client.connect()) {
        std::cerr << "Failed to connect to RknnSmi service" << std::endl;
        return -1;
    }
    std::cout << "Connected to RknnSmi service" << std::endl;
    
    bool success = true;
    
    if (cmdId == 0) {
        // Run all tests
        std::cout << "\n=== Running All Tests ===" << std::endl;
        
        // Test common commands
        std::vector<int> testCommands = {1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17, 18, 25, 26, 27, 28};
        
        for (int testCmd : testCommands) {
            success &= executeCommand(client, testCmd, deviceId, chipId);
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        }
        
        // Test multiple rapid calls
        std::cout << "\n--- Multiple Rapid Calls Test ---" << std::endl;
        for (int i = 0; i < 3; i++) {
            std::cout << "Rapid call " << (i+1) << "/3" << std::endl;
            success &= executeCommand(client, 5, deviceId, chipId);  // CPU info
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        
        // Test REPEAT_INFO command specifically
        std::cout << "\n--- REPEAT_INFO Command Test ---" << std::endl;
        std::cout << "Testing composite command that combines multiple system info calls..." << std::endl;
        success &= executeCommand(client, 27, deviceId, chipId);  // REPEAT_INFO
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));   
    } else {
        // Execute single command
        auto cmdMap = getCmdMap();
        if (cmdMap.find(cmdId) == cmdMap.end()) {
            std::cerr << "Error: Invalid command ID " << cmdId << std::endl;
            std::cout << "Use '" << argv[0] << " -h' to see available commands" << std::endl;
            client.disconnect();
            return -1;
        }
        
        success = executeCommand(client, cmdId, deviceId, chipId, value);
    }
    
    // Wait for all callbacks to complete
    std::this_thread::sleep_for(std::chrono::seconds(1));
    
    std::cout << "\n=== Test " << (success ? "Complete" : "Failed") << " ===" << std::endl;
    client.disconnect();
    
    return success ? 0 : -1;
}
