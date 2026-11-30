#!/bin/bash
# 部署 voice_agent 到 RK3576（adb）
# 用法: ./deploy.sh [设备IP:5555]
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
BIN=$SCRIPT_DIR/out/voice_agent
ADB=${ADB:-/home/jluo/yocto-rk3576/Android14/out/host/linux-x86/bin/adb}
DEST=/data/vendor/voice

if [ ! -f "$BIN" ]; then
    echo "ERROR: $BIN 不存在，请先运行 ./build.sh" >&2; exit 1
fi
if [ ! -x "$ADB" ]; then
    echo "ERROR: adb not found at $ADB" >&2; exit 1
fi

if [ "${1:-}" != "" ]; then
    echo "adb connect $1 ..."
    $ADB connect "$1"
fi

$ADB wait-for-device

echo "准备目录 $DEST ..."
$ADB shell su -c "mkdir -p $DEST/bin $DEST/asr $DEST/tts"

echo "推送二进制与脚本..."
$ADB push "$BIN" /data/local/tmp/voice_agent
$ADB push "$SCRIPT_DIR/mock/asr_mock.sh" /data/local/tmp/asr_mock.sh
$ADB push "$SCRIPT_DIR/mock/tts_mock.sh" /data/local/tmp/tts_mock.sh
$ADB shell su -c "mv /data/local/tmp/voice_agent $DEST/bin/voice_agent"
$ADB shell su -c "mv /data/local/tmp/asr_mock.sh $DEST/bin/asr_mock.sh"
$ADB shell su -c "mv /data/local/tmp/tts_mock.sh $DEST/bin/tts_mock.sh"
$ADB shell su -c "chmod 755 $DEST/bin/voice_agent $DEST/bin/*.sh"

# 首次部署写入默认配置（不覆盖已有）
if ! $ADB shell su -c "test -f $DEST/voice.conf"; then
    $ADB push "$SCRIPT_DIR/default.conf" /data/local/tmp/voice.conf
    $ADB shell su -c "mv /data/local/tmp/voice.conf $DEST/voice.conf"
    echo "已写入默认配置 $DEST/voice.conf（请修改 dst_mac / ASR / TTS）"
fi

echo
echo "部署完成。"
echo "  # 前台运行（调试）"
echo "  adb shell su -c '$DEST/bin/voice_agent --config $DEST/voice.conf --log-level debug'"
echo
echo "  # 若 init 服务已安装："
echo "  adb shell su -c 'setprop ctl.start voice_agent'"
