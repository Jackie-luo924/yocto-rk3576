#!/bin/bash
# eAVB 双向链路回环（板端，需 root）
# 前置：Jetson 已启动 eavb-mic-tx（上行 16k）与 eavb-audio-rx（下行 48k）
# 用法：./loopback.sh <Jetson_MAC> [eth0]
set -euo pipefail

VOICE_DIR=$(cd "$(dirname "$0")/.." && pwd)
ROOT=$(cd "$VOICE_DIR/.." && pwd)
EAVB_BIN=$ROOT/eavb/out/eavb_agent
ADB=${ADB:-$ROOT/Android14/out/host/linux-x86/bin/adb}
DST_MAC=${1:?用法: ./loopback.sh <Jetson_MAC> [eth0]}
IF=${2:-eth0}

[ -x "$EAVB_BIN" ] || { echo "先运行 eavb/build.sh"; exit 1; }

$ADB push "$EAVB_BIN" /data/local/tmp/eavb_agent >/dev/null
$ADB shell su -c "chmod 755 /data/local/tmp/eavb_agent"

echo "== 1) 上行监听 10s（Jetson 说话/放音）-> /data/local/tmp/up.pcm"
$ADB shell su -c "timeout 10 /data/local/tmp/eavb_agent --listener --if $IF \
  --stream-id 00:00:00:00:00:00:00:02 --rate 16000 --ch 1 \
  --out /data/local/tmp/up.pcm --verbose" || true

echo "== 2) 下行 1kHz 正弦 3s（需先生成 test_48k_stereo.pcm 并 push）"
$ADB shell su -c "test -f /data/local/tmp/test_48k_stereo.pcm" || \
  echo "   提示：先 push eavb/test_data/test_48k_stereo.pcm 到 /data/local/tmp/"

echo "完成。检查："
echo "  - Jetson 是否出声"
echo "  - 上行 up.pcm 用 sox/audacity 查看是否为清晰人声（无字节交换噪声）"
