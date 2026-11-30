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
#include <iostream>
#include <iomanip>
#include <unistd.h>
#include <ctime>

using aidl::rockchip::aidl::rknnsmi::RknnSmiClient;
using aidl::rockchip::aidl::rknnsmi::DeviceInfo;
using aidl::rockchip::aidl::rknnsmi::ChipInfo;
using aidl::rockchip::aidl::rknnsmi::CpuInfo;
using aidl::rockchip::aidl::rknnsmi::NpuInfo;
using aidl::rockchip::aidl::rknnsmi::MemoryInfo;

void printUsage(const char* prog) {
    std::cout << "Usage: " << prog << " <command> [options]" << std::endl;
    std::cout << "Commands:" << std::endl;
    std::cout << "  init                      # Initialize RKNN-SMI" << std::endl;
    std::cout << "  list                      # List all devices" << std::endl;
    std::cout << "  info <deviceId>           # Get device info" << std::endl;
    std::cout << "  chip <deviceId> <chipId>  # Get chip info" << std::endl;
    std::cout << "  cpu <deviceId> <chipId>   # Get CPU info" << std::endl;
    std::cout << "  npu <deviceId> <chipId>   # Get NPU info" << std::endl;
    std::cout << "  memory <deviceId> <chipId># Get memory info" << std::endl;
    std::cout << "  temp <deviceId> <chipId>  # Get temperature" << std::endl;
    std::cout << "  power <deviceId>          # Get power consumption" << std::endl;
    std::cout << "  setcpu <deviceId> <chipId> <freq>  # Set CPU frequency (MHz)" << std::endl;
    std::cout << "  setnpu <deviceId> <chipId> <freq>  # Set NPU frequency (MHz)" << std::endl;
    std::cout << "  reset <deviceId>          # Reset device" << std::endl;
    std::cout << "  version                   # Get version info" << std::endl;
    std::cout << "  monitor <deviceId> <chipId> # Monitor device (continuous)" << std::endl;
}

void printDeviceInfo(const DeviceInfo& device) {
    std::cout << "Device " << device.deviceId << ":" << std::endl;
    std::cout << "  Name: " << device.name << std::endl;
    std::cout << "  Description: " << device.description << std::endl;
}

void printChipInfo(const ChipInfo& chip) {
    std::cout << "Chip " << chip.chipId << ":" << std::endl;
    std::cout << "  Name: " << chip.name << std::endl;
    std::cout << "  Version: " << chip.version << std::endl;
}

void printCpuInfo(const CpuInfo& cpu) {
    std::cout << "CPU Information:" << std::endl;
    std::cout << "  Frequency: " << cpu.frequency << " MHz" << std::endl;
    std::cout << "  Utilization: " << cpu.utilization << "%" << std::endl;
    std::cout << "  Description: " << cpu.description << std::endl;
}

void printNpuInfo(const NpuInfo& npu) {
    std::cout << "NPU Information:" << std::endl;
    std::cout << "  Frequency: " << npu.frequency << " MHz" << std::endl;
    std::cout << "  Utilization: " << npu.utilization << "%" << std::endl;
    std::cout << "  Description: " << npu.description << std::endl;
}

void printMemoryInfo(const MemoryInfo& memory) {
    std::cout << "Memory Information:" << std::endl;
    std::cout << "  Total Size: " << memory.totalSize << " MB" << std::endl;
    std::cout << "  Free Size: " << memory.freeSize << " MB" << std::endl;
    std::cout << "  Used Size: " << (memory.totalSize - memory.freeSize) << " MB" << std::endl;
    std::cout << "  Utilization: " << std::fixed << std::setprecision(1) 
              << ((float)(memory.totalSize - memory.freeSize) / memory.totalSize * 100) << "%" << std::endl;
    std::cout << "  Description: " << memory.description << std::endl;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage(argv[0]);
        return -1;
    }

    RknnSmiClient client;
    client.setDebug(true);

    std::string command = argv[1];

    if (command == "init") {
        int ret = client.init();
        if (ret == 0) {
            std::cout << "RKNN-SMI initialized successfully" << std::endl;
        } else {
            std::cout << "Failed to initialize RKNN-SMI" << std::endl;
        }
        return ret;
    }
    
    // For all other commands, initialize first
    int ret = client.init();
    if (ret != 0) {
        std::cout << "Failed to initialize RKNN-SMI" << std::endl;
        return ret;
    }

    if (command == "list") {
        std::vector<DeviceInfo> devices;
        ret = client.getDeviceList(devices);
        if (ret >= 0) {
            std::cout << "Found " << devices.size() << " device(s):" << std::endl;
            for (const auto& device : devices) {
                printDeviceInfo(device);
            }
        } else {
            std::cout << "Failed to get device list" << std::endl;
        }
    }
    else if (command == "info" && argc >= 3) {
        int deviceId = std::stoi(argv[2]);
        DeviceInfo info;
        ret = client.getDeviceInfo(deviceId, info);
        if (ret == 0) {
            printDeviceInfo(info);
        } else {
            std::cout << "Failed to get device info" << std::endl;
        }
    }
    else if (command == "chip" && argc >= 4) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        ChipInfo info;
        ret = client.getChipInfo(deviceId, chipId, info);
        if (ret == 0) {
            printChipInfo(info);
        } else {
            std::cout << "Failed to get chip info" << std::endl;
        }
    }
    else if (command == "cpu" && argc >= 4) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        CpuInfo info;
        ret = client.getCpuInfo(deviceId, chipId, info);
        if (ret == 0) {
            printCpuInfo(info);
        } else {
            std::cout << "Failed to get CPU info" << std::endl;
        }
    }
    else if (command == "npu" && argc >= 4) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        NpuInfo info;
        ret = client.getNpuInfo(deviceId, chipId, info);
        if (ret == 0) {
            printNpuInfo(info);
        } else {
            std::cout << "Failed to get NPU info" << std::endl;
        }
    }
    else if (command == "memory" && argc >= 4) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        MemoryInfo info;
        ret = client.getMemoryInfo(deviceId, chipId, info);
        if (ret == 0) {
            printMemoryInfo(info);
        } else {
            std::cout << "Failed to get memory info" << std::endl;
        }
    }
    else if (command == "temp" && argc >= 4) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        int temperature = client.getTemperature(deviceId, chipId);
        if (temperature >= 0) {
            std::cout << "Temperature: " << std::fixed << std::setprecision(1) 
                      << (temperature / 1000.0) << "°C" << std::endl;
        } else {
            std::cout << "Failed to get temperature" << std::endl;
        }
    }
    else if (command == "power" && argc >= 3) {
        int deviceId = std::stoi(argv[2]);
        int power = client.getPower(deviceId);
        if (power >= 0) {
            std::cout << "Power consumption: " << std::fixed << std::setprecision(2) 
                      << (power / 1000.0) << "W" << std::endl;
        } else {
            std::cout << "Failed to get power consumption" << std::endl;
        }
    }
    else if (command == "setcpu" && argc >= 5) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        int frequency = std::stoi(argv[4]);
        ret = client.setCpuFreq(deviceId, chipId, frequency);
        if (ret == 0) {
            std::cout << "CPU frequency set to " << frequency << " MHz" << std::endl;
        } else {
            std::cout << "Failed to set CPU frequency" << std::endl;
        }
    }
    else if (command == "setnpu" && argc >= 5) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        int frequency = std::stoi(argv[4]);
        ret = client.setNpuFreq(deviceId, chipId, frequency);
        if (ret == 0) {
            std::cout << "NPU frequency set to " << frequency << " MHz" << std::endl;
        } else {
            std::cout << "Failed to set NPU frequency" << std::endl;
        }
    }
    else if (command == "reset" && argc >= 3) {
        int deviceId = std::stoi(argv[2]);
        ret = client.resetDevice(deviceId);
        if (ret == 0) {
            std::cout << "Device " << deviceId << " reset successfully" << std::endl;
        } else {
            std::cout << "Failed to reset device" << std::endl;
        }
    }
    else if (command == "version") {
        std::string version = client.getVersion();
        if (!version.empty()) {
            std::cout << "Version: " << version << std::endl;
        } else {
            std::cout << "Failed to get version" << std::endl;
        }
    }
    else if (command == "monitor" && argc >= 4) {
        int deviceId = std::stoi(argv[2]);
        int chipId = std::stoi(argv[3]);
        
        std::cout << "Monitoring device " << deviceId << ", chip " << chipId 
                  << " (Press Ctrl+C to stop)..." << std::endl;
        
        while (true) {
            std::cout << "\n=== " << std::time(nullptr) << " ===" << std::endl;
            
            // Get CPU info
            CpuInfo cpuInfo;
            if (client.getCpuInfo(deviceId, chipId, cpuInfo) == 0) {
                std::cout << "CPU: " << cpuInfo.frequency << " MHz, " 
                          << cpuInfo.utilization << "%" << std::endl;
            }
            
            // Get NPU info
            NpuInfo npuInfo;
            if (client.getNpuInfo(deviceId, chipId, npuInfo) == 0) {
                std::cout << "NPU: " << npuInfo.frequency << " MHz, " 
                          << npuInfo.utilization << "%" << std::endl;
            }
            
            // Get temperature
            int temperature = client.getTemperature(deviceId, chipId);
            if (temperature >= 0) {
                std::cout << "Temperature: " << std::fixed << std::setprecision(1) 
                          << (temperature / 1000.0) << "°C" << std::endl;
            }
            
            // Get power
            int power = client.getPower(deviceId);
            if (power >= 0) {
                std::cout << "Power: " << std::fixed << std::setprecision(2) 
                          << (power / 1000.0) << "W" << std::endl;
            }
            
            sleep(2); // Update every 2 seconds
        }
    }
    else {
        std::cout << "Unknown command: " << command << std::endl;
        printUsage(argv[0]);
        ret = -1;
    }

    return ret;
}
