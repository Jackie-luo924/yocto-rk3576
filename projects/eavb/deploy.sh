#!/bin/bash
# eavb_agent 部署到 RK3576（通过 adb）
# 用法: ./deploy.sh [设备IP:5555]   # 不传则用 USB adb
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
BIN=$SCRIPT_DIR/out/eavb_agent
ADB=${ADB:-/home/jluo/yocto-rk3576/Android14/out/host/linux-x86/bin/adb}

if [ ! -f "$BIN" ]; then
    echo "ERROR: $BIN 不存在，请先运行 ./build.sh" >&2; exit 1
fi
if [ ! -x "$ADB" ]; then
    echo "ERROR: adb not found at $ADB" >&2; exit 1
fi

# 连接设备
if [ "${1:-}" != "" ]; then
    echo "adb connect $1 ..."
    $ADB connect "$1"
fi

echo "=== 设备列表 ==="
$ADB devices

# 等待设备
echo "等待设备..."
$ADB wait-for-device

# 推送
echo "推送 eavb_agent ..."
$ADB push "$BIN" /data/local/tmp/eavb_agent
$ADB shell chmod 755 /data/local/tmp/eavb_agent

# 验证可执行（打印 usage 以确认 ELF 可加载）
echo "=== 验证可执行性 ==="
$ADB shell su -c '/data/local/tmp/eavb_agent' 2>&1 | head -5 || true

echo
echo "部署完成。运行示例："
echo "  # 下行 Talker（RK3576 -> Jetson，48k/16/2ch）"
echo "  adb shell su -c '/data/local/tmp/eavb_agent --talker --if eth0 \\"
echo "    --stream-id 00:00:00:00:00:00:00:01 --rate 48000 --ch 2 \\"
echo "    --dst-mac <Jetson_MAC> < /data/local/tmp/test_48k_stereo.pcm'"
echo
echo "  # 上行 Listener（Jetson -> RK3576，16k/16/1ch）"
echo "  adb shell su -c '/data/local/tmp/eavb_agent --listener --if eth0 \\"
echo "    --stream-id 00:00:00:00:00:00:00:02 --rate 16000 --ch 1 \\"
echo "    --out /data/local/tmp/up.pcm --verbose'"
