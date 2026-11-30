#
# Copyright (c) 2023 Rockchip Electronics Co., Ltd
#

# GPU Profiling
PRODUCT_VENDOR_PROPERTIES += graphics.gpu.profiler.support=true

PRODUCT_PACKAGES += \
    displayd \
    libion

PRODUCT_PACKAGES += \
    RockchipPinnerService

# hdcp2
PRODUCT_PACKAGES += \
    hdcp2_tx_rx

# eAVB native agent（/vendor/bin/eavb_agent，随镜像固化）
PRODUCT_PACKAGES += \
    eavb_agent

# eAVB 是唯一输出通路，STREAM_MUSIC 默认音量必须拉满：
# 框架默认 index 5/15 在该音量曲线上只有 -26dB，对端几乎听不到。
# 数据分区被清空/首次开机时生效；已开机设备仍以 Settings 中持久化的值为准。
PRODUCT_PROPERTY_OVERRIDES += \
    ro.config.media_vol_default=15

# 自研远程桌面被控端（WP1：fork scrcpy server，TCP 传输，不依赖 adb）
# 产物：/system/app/RkRemote/RkRemote.apk，由 init 通过 app_process 加载
# 控制端（WP4 骨架）：/system/app/RkRemoteClient/RkRemoteClient.apk
#   用公共 SDK 构建（sdk_version=current），可 pm install 到手机
PRODUCT_PACKAGES += \
    RkRemote \
    RkRemoteClient

# enable this for support f2fs with data partion
BOARD_USERDATAIMAGE_FILE_SYSTEM_TYPE := f2fs

# This ensures the needed build tools are available.
# TODO: make non-linux builds happy with external/f2fs-tool; system/extras/f2fs_utils
ifeq ($(HOST_OS),linux)
  TARGET_USERIMAGES_USE_F2FS := true
endif

PRODUCT_COPY_FILES += \
    vendor/rockchip/common/bin/$(TARGET_ARCH)/busybox:recovery/root/sbin/busybox

PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/init.rk3576.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.rk3576.rc \
    $(LOCAL_PATH)/wake_lock_filter.xml:system/etc/wake_lock_filter.xml \
    $(LOCAL_PATH)/package_performance.xml:$(TARGET_COPY_OUT_ODM)/etc/package_performance.xml \
    $(TARGET_DEVICE_DIR)/media_profiles_default.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml\
    $(LOCAL_PATH)/eavb-bridge-setup.sh:$(TARGET_COPY_OUT_VENDOR)/bin/eavb-bridge-setup.sh \
    $(LOCAL_PATH)/remote-desktop-setup.sh:$(TARGET_COPY_OUT_VENDOR)/bin/remote-desktop-setup.sh \
    $(LOCAL_PATH)/ptp4l-eavb.cfg:$(TARGET_COPY_OUT_VENDOR)/etc/ptp4l-eavb.cfg

# SSH 服务（dropbear，静态 aarch64，仅密钥登录）
# 同一 multi-binary 以不同文件名安装，argv[0] 决定以 dropbear / sftp-server 运行
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/ssh/dropbear-multi:$(TARGET_COPY_OUT_VENDOR)/bin/dropbear \
    $(LOCAL_PATH)/ssh/dropbear-multi:$(TARGET_COPY_OUT_VENDOR)/bin/dropbearkey \
    $(LOCAL_PATH)/ssh/dropbear-multi:$(TARGET_COPY_OUT_VENDOR)/bin/sftp-server \
    $(LOCAL_PATH)/ssh/ssh-setup.sh:$(TARGET_COPY_OUT_VENDOR)/bin/ssh-setup.sh \
    $(LOCAL_PATH)/ssh/authorized_keys:$(TARGET_COPY_OUT_VENDOR)/etc/dropbear/authorized_keys

# VNC 服务（rkvnc，静态 aarch64，root 运行）
# 手机用任意 VNC 客户端连接 <IP>:5900 即可，默认密码见 persist.rkvnc.password
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/rkvnc/rkvnc:$(TARGET_COPY_OUT_VENDOR)/bin/rkvnc \
    $(LOCAL_PATH)/rkvnc/rkvnc-setup.sh:$(TARGET_COPY_OUT_VENDOR)/bin/rkvnc-setup.sh

# WiFi 固件（AP6256 = CYW43455，bcmdhd 驱动）
# 内核配置 CONFIG_BCMDHD_FW_PATH 指向 fw_bcmdhd.bin，但实际固件为 fw_bcm43455c0_ag.bin
# 直接复制为 bcmdhd 期望的文件名，否则驱动无法加载固件、wlan0 不出现
PRODUCT_COPY_FILES += \
    vendor/rockchip/common/wifi/firmware/fw_bcm43455c0_ag.bin:$(TARGET_COPY_OUT_VENDOR)/etc/firmware/fw_bcmdhd.bin \
    vendor/rockchip/common/wifi/firmware/fw_bcm43455c0_ag_apsta.bin:$(TARGET_COPY_OUT_VENDOR)/etc/firmware/fw_bcmdhd_apsta.bin \
    vendor/rockchip/common/wifi/firmware/fw_bcm43455c0_ag_p2p.bin:$(TARGET_COPY_OUT_VENDOR)/etc/firmware/fw_bcmdhd_p2p.bin \
    vendor/rockchip/common/wifi/firmware/nvram_ap6256.txt:$(TARGET_COPY_OUT_VENDOR)/etc/firmware/nvram.txt

# 远程桌面：无屏幕设备开机默认网络配置（烧录后全自动，无需 USB 配置）
#   - 自动连接指定 WiFi（cmd wifi connect-network）
#   - 固化静态 IP 为 wlan0 主地址（开机脚本改写 WifiConfigStore.xml，不再出现 DHCP 地址如 .101）
#   - 固化开启 ADB over TCP 5555（adbd 启动即监听，不依赖开机脚本时序）
# 所有项均可通过 persist 属性在运行时覆盖：setprop persist.remote.wifi.static_ip <new>
#   static_gateway / static_prefix / static_dns 可选，不设则默认从 static_ip 推导
# 注意：WiFi 密码明文写于镜像，仅适用于自有开发网络，量产前请移除
PRODUCT_PROPERTY_OVERRIDES += \
    persist.remote.wifi.ssid=TP-LINK_5G_3578 \
    persist.remote.wifi.password=lucky2025 \
    persist.remote.wifi.static_ip=192.168.0.70 \
    persist.remote.wifi.static_gateway=192.168.0.1 \
    persist.remote.wifi.static_prefix=24 \
    persist.remote.wifi.static_dns=192.168.0.1 \
    persist.adb.tcp.port=5555 \
    persist.rkvnc.password=rk3576 \
    persist.remote.enabled=1 \
    persist.remote.signal_port=18787 \
    persist.remote.video_port=18788 \
    persist.remote.control_port=18789 \
    persist.remote.display_id=0 \
    persist.remote.start_app=com.android.launcher3 \
    persist.remote.token=rk3576 \
    persist.remote.log_level=INFO \
    ro.adb.secure=0

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.opengles.aep.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.opengles.aep.xml

# copy xml files for Vulkan features.
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.vulkan.compute-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.compute-0.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level-0.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-1.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level-1.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_0_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version-1_0_3.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_1.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version-1_1.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version-1_3.xml \
    frameworks/native/data/etc/android.software.vulkan.deqp.level-2019-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.vulkan.deqp.level-2019-03-01.xml \
    frameworks/native/data/etc/android.software.vulkan.deqp.level-2020-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.vulkan.deqp.level-2020-03-01.xml \
    frameworks/native/data/etc/android.software.vulkan.deqp.level-2021-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.vulkan.deqp.level-2021-03-01.xml \
    frameworks/native/data/etc/android.software.vulkan.deqp.level-2022-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.vulkan.deqp.level-2022-03-01.xml

# Get the long list of APNs
PRODUCT_COPY_FILES += vendor/rockchip/common/phone/etc/apns-full-conf.xml:system/etc/apns-conf.xml
PRODUCT_COPY_FILES += vendor/rockchip/common/phone/etc/spn-conf.xml:system/etc/spn-conf.xml
PRODUCT_PROPERTY_OVERRIDES += \
    ro.product.ota.host = 192.168.1.1:8888 \
    ro.vendor.sdkversion = $(CURRENT_SDK_VERSION) \
    vendor.gralloc.disable_afbc = 0

PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/public.libraries.txt:vendor/etc/public.libraries.txt

USE_PRODUCT_HDCP2_HDMI_FW := $(shell test -f $(LOCAL_PATH)/hdcp2_hdmi.fw && echo true)
ifeq ($(strip $(USE_PRODUCT_HDCP2_HDMI_FW)), true)
    PRODUCT_COPY_FILES += \
        $(LOCAL_PATH)/hdcp2_hdmi.fw:vendor/firmware/hdcp2_hdmi.fw
endif

#
# add Rockchip properties here
#
PRODUCT_PROPERTY_OVERRIDES += \
                ro.ril.ecclist=112,911 \
                ro.opengles.version=196610 \
                wifi.interface=wlan0 \
                ro.audio.monitorOrientation=true \
                debug.nfc.fw_download=false \
                debug.nfc.se=false \
                vendor.hwc.compose_policy=1 \
                sys.wallpaper.rgb565=0 \
                sf.power.control=2073600 \
                sys.rkadb.root=0 \
                ro.sf.fakerotation=false \
                ro.tether.denied=false \
                sys.resolution.changed=false \
                ro.default.size=100 \
                ro.product.usbfactory=rockchip_usb \
                wifi.supplicant_scan_interval=15 \
                ro.factory.tool=0 \
                ro.kernel.android.checkjni=0 \
                ro.build.shutdown_timeout=6 \
                persist.enable_task_snapshots=false \
                ro.vendor.frameratelock=true

PRODUCT_LOCALES := zh_CN
PRODUCT_PROPERTY_OVERRIDES += persist.sys.timezone=Asia/Shanghai
PRODUCT_SYSTEM_EXT_PROPERTIES += ro.lockscreen.disable.default=true

