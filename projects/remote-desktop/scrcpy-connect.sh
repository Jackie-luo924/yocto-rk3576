#!/bin/bash
# PC 端：通过 Tailscale 连接 RK3576 并启动 scrcpy 虚拟显示
#
# 用法:
#   ./scrcpy-connect.sh <RK3576的Tailscale IP>
#   ./scrcpy-connect.sh 100.64.1.2
#
# 前置:
#   1. PC 已安装 Tailscale 并登录同一 tailnet
#   2. PC 已安装 scrcpy (>= v3.0，支持 --new-display)
#   3. RK3576 已运行 setup-rk3576.sh
#
set -euo pipefail

ADB=${ADB:-adb}
SCRCPY=${SCRCPY:-scrcpy}

# 虚拟显示参数（与 setup-rk3576.sh 保持一致）
VD_WIDTH=${VD_WIDTH:-1920}
VD_HEIGHT=${VD_HEIGHT:-1080}
VD_DPI=${VD_DPI:-320}
# 5G 弱网卡率/码率
BIT_RATE=${BIT_RATE:-4M}
MAX_FPS=${MAX_FPS:-30}

if [ $# -lt 1 ]; then
    echo "用法: $0 <RK3576的Tailscale IP>"
    echo "示例: $0 100.64.1.2"
    exit 1
fi

RK_IP="$1"
RK_ADDR="${RK_IP}:5555"

echo "==> 前置检查"
for tool in "$ADB" "$SCRCPY"; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "ERROR: $tool 未安装" >&2
        exit 1
    fi
done
echo "    adb:    $($ADB version 2>/dev/null | head -1)"
echo "    scrcpy: $($SCRCPY --version 2>/dev/null | head -1)"

# 检查 scrcpy 版本是否支持 --new-display (>= 3.0)
SCRCPY_VER=$($SCRCPY --version 2>/dev/null | head -1 | cut -d. -f1)
if [ "$SCRCPY_VER" -lt 3 ] 2>/dev/null; then
    echo "ERROR: scrcpy 版本过低 (需 >= 3.0 支持 --new-display)" >&2
    echo "请升级: https://github.com/Genymobile/scrcpy/releases" >&2
    exit 1
fi

echo
echo "==> 连接 RK3576 ($RK_ADDR)"
$ADB connect "$RK_ADDR"
sleep 1
$ADB -s "$RK_ADDR" wait-for-device

echo
echo "==> 启动 scrcpy 虚拟显示"
echo "    分辨率: ${VD_WIDTH}x${VD_HEIGHT} @ ${VD_DPI}dpi"
echo "    码率: $BIT_RATE, 帧率: ${MAX_FPS}fps (5G 弱网可调低)"
echo

exec $SCRCPY \
    -s "$RK_ADDR" \
    --new-display="${VD_WIDTH}x${VD_HEIGHT}/${VD_DPI}" \
    --bit-rate "$BIT_RATE" \
    --max-fps "$MAX_FPS" \
    --audio-bit-rate 128K \
    --stay-awake \
    --turn-screen-off
