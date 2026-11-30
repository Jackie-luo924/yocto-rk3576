#!/bin/bash
# 主机编译（开发/联调用），产物 voice/out/voice_agent_host
set -euo pipefail

VOICE_DIR=$(cd "$(dirname "$0")/.." && pwd)
ROOT=$(cd "$VOICE_DIR/.." && pwd)
EAVB=$ROOT/eavb
OUT=$VOICE_DIR/out

mkdir -p "$OUT"

gcc -std=gnu11 -O2 -g -Wall -Wextra -pthread \
    -I"$VOICE_DIR/voice_agent" -I"$EAVB/libavtp/include" \
    "$VOICE_DIR/voice_agent"/*.c \
    "$EAVB/libavtp/src/avtp.c" \
    "$EAVB/libavtp/src/avtp_aaf.c" \
    "$EAVB/libavtp/src/avtp_stream.c" \
    -lm -o "$OUT/voice_agent_host"

echo "OK -> $OUT/voice_agent_host"
