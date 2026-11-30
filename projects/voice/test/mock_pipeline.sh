#!/bin/bash
# 主机全链路 mock 回环：
#   PCM 文件 -> VAD -> mock ASR -> 唤醒 -> 快速命令/LLM(mock) -> mock TTS -> 下行 PCM 文件
set -euo pipefail

VOICE_DIR=$(cd "$(dirname "$0")/.." && pwd)
BIN=$VOICE_DIR/out/voice_agent_host

if [ ! -x "$BIN" ]; then
    "$VOICE_DIR/test/host_build.sh"
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "ERROR: 需要 python3 生成测试 PCM" >&2
    exit 1
fi

TMP=$(mktemp -d /tmp/voice_pipeline.XXXXXX)
trap 'rm -rf "$TMP"' EXIT

UP=$TMP/uplink.pcm
DOWN=$TMP/downlink.pcm
QUEUE=$TMP/asr.txt
LOG=$TMP/agent.log
CONF=$TMP/voice.conf

python3 - "$UP" <<'PY'
import math, struct, sys
rate = 16000
out = bytearray()
# 3 轮：1.2s 1kHz 音（模拟人声段） + 1.8s 静音
for _ in range(3):
    for i in range(int(rate * 1.2)):
        out += struct.pack('<h', int(8000 * math.sin(2 * math.pi * 1000 * i / rate)))
    out += b'\x00\x00' * int(rate * 1.8)
open(sys.argv[1], 'wb').write(out)
PY

printf '你好机器人\n停\n现在几点了\n' > "$QUEUE"

cat > "$CONF" <<EOF
voice.enabled = true
voice.log.level = debug
voice.audio.backend = file
voice.audio.ifname = lo
voice.audio.uplink_file = $UP
voice.audio.downlink_file = $DOWN
voice.audio.file_loop = false
voice.audio.ring_ms = 2000
voice.vad.threshold = 0.02
voice.vad.silence_ms = 500
voice.vad.min_speech_ms = 200
voice.vad.preroll_ms = 300
voice.kws.mode = asr
voice.kws.phrase = 你好机器人
voice.kws.followup_ms = 8000
voice.asr.cmd = $VOICE_DIR/mock/asr_mock.sh
voice.asr.timeout_ms = 3000
voice.tts.cmd = $VOICE_DIR/mock/tts_mock.sh
voice.tts.timeout_ms = 8000
voice.llm.url = mock://chat
voice.intent.url = mock://intent
voice.state_file = $TMP/state
voice.health_file = $TMP/health
EOF

VOICE_MOCK_ASR_FILE="$QUEUE" "$BIN" --config "$CONF" > "$LOG" 2>&1 &
PID=$!

for _ in $(seq 1 300); do
    if grep -q "现在是十二点整" "$LOG" 2>/dev/null; then break; fi
    if ! kill -0 "$PID" 2>/dev/null; then break; fi
    sleep 0.1
done

kill -TERM "$PID" 2>/dev/null || true
wait "$PID" 2>/dev/null || true

fail=0
check() {
    if grep -q "$1" "$LOG"; then
        echo "PASS: $2"
    else
        echo "FAIL: $2"
        fail=1
    fi
}

check "唤醒命中(ASR)" "唤醒词命中"
check "robot.stop" "快速命令下发停车"
check "已停车" "停车口播"
check "现在是十二点整" "LLM 回答口播"

if [ -s "$DOWN" ]; then
    echo "PASS: 下行 PCM $(stat -c%s "$DOWN") 字节"
else
    echo "FAIL: 下行 PCM 为空"
    fail=1
fi

echo "---- 关键日志 ----"
grep -E "唤醒|ASR:|快速命令|播报|意图|LLM 完成|状态:" "$LOG" | head -40 || true
echo "------------------"

exit $fail
