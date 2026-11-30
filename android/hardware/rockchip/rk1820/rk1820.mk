#
# Copyright 2025 Rockchip Limited
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

# Host STR integration is opt-in, independently of general RK1820 support.
ifeq ($(strip $(BOARD_RK182X_POWER_CONTROL)),true)
$(call soong_config_set,rockchip_power,rk182x,true)
BOARD_SEPOLICY_DIRS += hardware/rockchip/rk1820/rknn-smi/power/sepolicy
# Match device/rockchip/common/device.mk's Car product selection. A vehicle
# board can also run ordinary AOSP, where carservice_app is not defined.
ifeq ($(strip $(TARGET_BOARD_PLATFORM_PRODUCT)),car)
BOARD_SEPOLICY_DIRS += packages/services/Car/car_product/sepolicy/rknnsmi
endif
# Full RK1820 products already install these in the block below.
ifneq ($(BOARD_RK1820_SUPPORT),true)
PRODUCT_PACKAGES += rockchip.aidl.rknnsmi-service
BOARD_SEPOLICY_DIRS += hardware/rockchip/rk1820/rknn-smi/default/sepolicy
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += \
    hardware/rockchip/rk1820/rknn-smi/default/frameworks_rockchip.aidl.rknnsmi-service.xml
endif
else
$(call soong_config_set,rockchip_power,rk182x,false)
endif

ifeq ($(BOARD_RK1820_SUPPORT),true)

BOARD_SEPOLICY_DIRS += \
    hardware/rockchip/rk1820/sepolicy \
    hardware/rockchip/rk1820/rknn-smi/default/sepolicy \
    hardware/rockchip/rk1820/rknn-model-test/default/sepolicy

PRODUCT_PACKAGES += \
    pcie_upgrade_tool \
    upgrade_tool \
    rknn_upgrade_tool \
    update_img \
    rknn3_transfer_proxy \
    rknn-smi \
    rknn-console \
    rknn-mdns \
    rknn3-model \
    librknn3_api \
    librknn3_api_rkcp \
    librknn3_downloader \
    rknn3_model_test \
    rknn3_session_test \
    rkllm3-server \
    rknn3_llm_cli \
    rknn3_llm_step_decode \
    rknn3_model_info \
    pcie_speed_test_rc_bin \
    rockchip.aidl.rknnsmi-service \
    rockchip.aidl.rknnsmi \
    librknnsmi_client \
    RegisterDemo \
    RunOnceTest \
    lspci_vendor \
    rockchip.aidl.rknnmodeltest-service \
    rockchip.aidl.rknnmodeltest \
    rknn_model_test_client

DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += \
    hardware/rockchip/rk1820/rknn-smi/default/frameworks_rockchip.aidl.rknnsmi-service.xml \
    hardware/rockchip/rk1820/rknn-model-test/default/frameworks_rknnmodeltest-rockchip.xml

PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.rknnsmi.enabled=true


else
PRODUCT_PACKAGES += \
	librknn3_api \
	librknn3_api_native
endif
