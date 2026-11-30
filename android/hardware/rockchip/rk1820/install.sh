#!/bin/bash
adb root
sleep 3
adb remount
sleep 3

adb push firmware_update/pcie_upgrade_tool /vendor/bin/
adb push firmware_update/upgrade_tool /vendor/bin/
adb push firmware_update/rknn_upgrade_tool /vendor/bin/
adb push firmware_update/rknn-smi /vendor/bin/
adb push firmware_update/rknn-console /vendor/bin/
adb push firmware_update/rknn-mdns /vendor/bin/
adb push firmware_update/rknn3-model /vendor/bin
adb push firmware_update/rknn3_model_info /vendor/bin
adb push firmware_update/rknn3_model_test /vendor/bin/
adb push firmware_update/rknn3_llm_cli /vendor/bin/
adb push firmware_update/rknn3_llm_step_decode /vendor/bin/
adb push firmware_update/rknn3_session_test /vendor/bin/
adb push firmware_update/rknn3_transfer_proxy /vendor/bin/
adb push firmware_update/pcie_speed_test_rc /vendor/bin/
adb push firmware_update/lspci_vendor /vendor/bin/
adb push firmware_update/rkllm3-server /vendor/bin/

adb push firmware_update/librknn3_api.so /vendor/lib64/
adb push firmware_update/librknn3_api_native.so /vendor/lib64/
adb push firmware_update/librknn3_api_rkcp.so /vendor/lib64/
adb push firmware_update/librknn3_downloader.so /vendor/lib64/
adb push firmware_update/librkllm3-server/librkllm3-server.so /vendor/lib64/

adb shell mkdir -p /vendor/etc/rk1820
adb shell mkdir -p /vendor/etc/rknn
adb push firmware_update/firmware/rknn3_rk1820.img /vendor/etc/rk1820/update.img

adb push firmware_update/init.rk1820_firmware_update_server.rc /vendor/etc/init/

echo "All files pushed successfully!"
echo "Press Enter to close..."
read -r
