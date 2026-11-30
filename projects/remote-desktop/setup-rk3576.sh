#!/bin/bash
# RK3576 远程桌面一键配置脚本（Tailscale + scrcpy 虚拟显示）
#
# 用途：在 RK3576 Android 14 上完成以下配置：
#   1. 开启 ADB over TCP（5555），供 scrcpy 客户端远程连接
#   2. 设置虚拟显示默认分辨率 / DPI（scrcpy --new-display 时的 fallback）
#   3. 安装 Tailscale APK 并引导登录（支持 auth key 一键登录）
#   4. （可选）配置开机自启 ADB TCP
#
# 用法:
#   ./setup-rk3576.sh                     # USB 连接的设备
#   ./setup-rk3576.sh 192.168.1.2:5555    # 已开启 TCP 的设备
#   ./setup-rk3576.sh --authkey tskey-xxx # 用 Tailscale auth key 免扫码登录
#
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
ADB=${ADB:-/home/jluo/yocto-rk3576/Android14/out/host/linux-x86/bin/adb}
TAILSCALE_APK=${TAILSCALE_APK:-$SCRIPT_DIR/tailscale.apk}

# 默认虚拟显示参数（可通过环境变量覆盖）
VD_WIDTH=${VD_WIDTH:-1920}
VD_HEIGHT=${VD_HEIGHT:-1080}
VD_DPI=${VD_DPI:-320}

# WiFi 自动连接配置（可选，通过环境变量传入）
WIFI_SSID=${WIFI_SSID:-}
WIFI_PASSWORD=${WIFI_PASSWORD:-}
STATIC_IP=${STATIC_IP:-}

AUTHKEY=""
DEVICE=""

# ---------- 参数解析 ----------
for arg in "$@"; do
    case "$arg" in
        --authkey=*) AUTHKEY="${arg#*=}" ;;
        --authkey)   AUTHKEY="${2:-}"; shift ;;
        --wifi-ssid=*) WIFI_SSID="${arg#*=}" ;;
        --wifi-password=*) WIFI_PASSWORD="${arg#*=}" ;;
        --static-ip=*) STATIC_IP="${arg#*=}" ;;
        --help|-h)
            grep '^#' "$0" | sed 's/^# \{0,1\}//'
            exit 0 ;;
        *) DEVICE="$arg" ;;
    esac
done

# ---------- 前置检查 ----------
if [ ! -x "$ADB" ]; then
    echo "ERROR: adb not found at $ADB (设置 ADB 环境变量覆盖)" >&2
    exit 1
fi

# ---------- 连接设备 ----------
if [ -n "$DEVICE" ]; then
    echo "==> adb connect $DEVICE"
    "$ADB" connect "$DEVICE"
fi

echo "==> 设备列表"
"$ADB" devices
"$ADB" wait-for-device

# 确认 root 权限（userdebug 版本）
echo "==> 检查 root 权限"
"$ADB" root 2>/dev/null || true
"$ADB" wait-for-device

# ============================================================
# 1. 开启 ADB over TCP（端口 5555）
# ============================================================
echo
echo "==> [1/4] 开启 ADB over TCP (5555)"
"$ADB" shell "setprop persist.adb.tcp.port 5555"
# 立即生效（重启后由 persist 属性自动恢复）
"$ADB" shell "stop adbd && start adbd" 2>/dev/null || true
sleep 2
# 验证
PORT=$("$ADB" shell "getprop persist.adb.tcp.port" | tr -d '\r')
echo "    persist.adb.tcp.port = $PORT"
if [ "$PORT" = "5555" ]; then
    echo "    ✅ ADB TCP 已开启，重启后保持"
else
    echo "    ⚠️  ADB TCP 端口设置可能未生效，请检查"
fi

# ============================================================
# 2. 设置虚拟显示默认分辨率 / DPI
# ============================================================
echo
echo "==> [2/4] 设置虚拟显示默认参数 (${VD_WIDTH}x${VD_HEIGHT} @ ${VD_DPI}dpi)"
# wm size / density 在无物理显示时可能无默认显示，设置后 scrcpy --new-display 会参考
"$ADB" shell "wm size ${VD_WIDTH}x${VD_HEIGHT}" 2>/dev/null || true
"$ADB" shell "wm density ${VD_DPI}" 2>/dev/null || true
echo "    （这两项为 scrcpy --new-display 的 fallback，实际以客户端参数为准）"

# ============================================================
# 2.5 WiFi 自动连接配置（写入 persist 属性，开机脚本自动连接）
# ============================================================
echo
echo "==> [2.5/4] WiFi 自动连接配置"
if [ -n "$WIFI_SSID" ]; then
    "$ADB" shell "setprop persist.remote.wifi.ssid '$WIFI_SSID'"
    if [ -n "$WIFI_PASSWORD" ]; then
        "$ADB" shell "setprop persist.remote.wifi.password '$WIFI_PASSWORD'"
        echo "    WiFi 自动连接已配置: SSID=$WIFI_SSID (WPA2)"
    else
        "$ADB" shell "setprop persist.remote.wifi.password ''"
        echo "    WiFi 自动连接已配置: SSID=$WIFI_SSID (开放网络)"
    fi
else
    echo "    未提供 WiFi SSID，跳过自动连接配置。"
    echo "    如需配置：./setup-rk3576.sh --wifi-ssid=MyWiFi --wifi-password=12345678"
fi

# 静态 IP 配置（可选，局域网模式推荐，手机端永远连固定地址）
if [ -n "$STATIC_IP" ]; then
    "$ADB" shell "setprop persist.remote.wifi.static_ip '$STATIC_IP'"
    echo "    静态 IP 已配置: $STATIC_IP（开机后 wlan0 附加此地址）"
fi

# ============================================================
# 3. 安装并配置 Tailscale
# ============================================================
echo
echo "==> [3/4] 安装 Tailscale"

TS_INSTALLED=$("$ADB" shell "pm list packages com.tailscale.ipn" | tr -d '\r')
if [ -n "$TS_INSTALLED" ]; then
    echo "    Tailscale 已安装，跳过"
else
    if [ -f "$TAILSCALE_APK" ]; then
        echo "    安装 $TAILSCALE_APK ..."
        "$ADB" install -r "$TAILSCALE_APK"
    else
        echo "    ⚠️  未找到 $TAILSCALE_APK"
        echo "    请从 https://tailscale.com/download/android 下载后放到本目录，"
        echo "    或设置 TAILSCALE_APK 环境变量指向 APK 路径。"
        echo "    跳过 Tailscale 安装（后续可手动安装）。"
    fi
fi

# Tailscale 登录
TS_INSTALLED=$("$ADB" shell "pm list packages com.tailscale.ipn" | tr -d '\r')
if [ -n "$TS_INSTALLED" ]; then
    echo
    echo "==> 启动 Tailscale"
    # 设置开机自启属性（init.rk3576.rc 中的 remote-desktop-setup 会读取）
    "$ADB" shell "setprop persist.remote.tailscale.enable 1"
    echo "    persist.remote.tailscale.enable = 1（开机自启已开启）"
    # 启动 Tailscale 前台服务
    "$ADB" shell "am start-foreground-service -n com.tailscale.ipn/.IPNService" 2>/dev/null || \
    "$ADB" shell "monkey -p com.tailscale.ipn 1" 2>/dev/null || true

    if [ -n "$AUTHKEY" ]; then
        echo "    使用 auth key 登录..."
        # Tailscale Android 版暴露了一个登录 intent；若失败则提示手动操作
        "$ADB" shell "am start -a android.intent.action.VIEW -d 'tailscale://login?key=$AUTHKEY' com.tailscale.ipn" 2>/dev/null || \
        echo "    ⚠️  自动登录 intent 失败，请在 Tailscale App 内输入 auth key"
    else
        echo "    请在 RK3576 的 Tailscale App 中完成登录（扫码或账号）。"
        echo "    若设备无显示，可用 auth key：./setup-rk3576.sh --authkey tskey-xxx"
    fi
fi

# ============================================================
# 4. 获取 Tailscale IP 并输出连接信息
# ============================================================
echo
echo "==> [4/4] 网络信息"

# 等待 Tailscale 接口出现
echo "    等待 tailscale0 接口（最多 30s）..."
TS_IP=""
for i in $(seq 1 15); do
    TS_IP=$("$ADB" shell "ip addr show tailscale0 2>/dev/null | grep 'inet ' | awk '{print \$2}' | cut -d/ -f1" | tr -d '\r')
    [ -n "$TS_IP" ] && break
    sleep 2
done

# 获取 wwan0 / wlan0 IP 用于参考
WAN_IP=$("$ADB" shell "ip route get 8.8.8.8 2>/dev/null | awk '{print \$7; exit}'" | tr -d '\r' || echo "N/A")

# 获取 wlan0 IP（局域网模式）
WLAN_IP=$("$ADB" shell "ip addr show wlan0 2>/dev/null | grep 'inet ' | awk '{print \$2}' | cut -d/ -f1 | head -1" | tr -d '\r' || echo "N/A")

echo
echo "============================================="
echo "  RK3576 远程桌面 — 配置完成"
echo "============================================="
echo "  ADB 端口     : 5555"
echo "  虚拟显示     : ${VD_WIDTH}x${VD_HEIGHT} @ ${VD_DPI}dpi"
if [ -n "$TS_IP" ]; then
    echo "  Tailscale IP : $TS_IP"
fi
if [ -n "$STATIC_IP" ]; then
    echo "  静态 IP      : $STATIC_IP (局域网，手机连此地址)"
fi
echo "  wlan0 IP     : $WLAN_IP"
echo "  出口 IP      : $WAN_IP"
echo
if [ -n "$TS_IP" ]; then
    echo "  PC 端连接（Tailscale）："
    echo "    adb connect $TS_IP:5555"
    echo "    scrcpy -s $TS_IP:5555 --new-display=${VD_WIDTH}x${VD_HEIGHT}/${VD_DPI}"
    echo
    echo "  手机端：安装 Tailscale + scrcpy 客户端，输入 $TS_IP:5555"
elif [ -n "$STATIC_IP" ]; then
    echo "  PC 端连接（局域网）："
    echo "    adb connect $STATIC_IP:5555"
    echo "    scrcpy -s $STATIC_IP:5555 --new-display=${VD_WIDTH}x${VD_HEIGHT}/${VD_DPI}"
    echo
    echo "  手机端（局域网）：安装 scrcpy 客户端，输入 $STATIC_IP:5555"
elif [ "$WLAN_IP" != "N/A" ] && [ -n "$WLAN_IP" ]; then
    echo "  PC 端连接（局域网）："
    echo "    adb connect $WLAN_IP:5555"
    echo "    scrcpy -s $WLAN_IP:5555 --new-display=${VD_WIDTH}x${VD_HEIGHT}/${VD_DPI}"
    echo
    echo "  手机端（局域网）：安装 scrcpy 客户端，输入 $WLAN_IP:5555"
else
    echo "  ⚠️  未获取到 IP，请确认 RK3576 已连 WiFi 或配置 --static-ip"
fi
echo "============================================="
