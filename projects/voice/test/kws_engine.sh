#!/bin/bash
# KWS 引擎路径回归：mock KWS 常开 -> 唤醒 -> 命令 -> LLM
set -euo pipefail

VOICE_DIR=$(cd "$(dirname "$0")/.." && pwd)
BIN=$VOICE_DIR/out/voice_agent_host

if [ ! -x "$BIN" ]; then
    "$VOICE_DIR/test/host_build.sh"
fi

TMP=$(mktemp -d /tmp/voice_kws.XXXXXX)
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
for _ in range(2):
    for i in range(int(rate * 1.2)):
        out += struct.pack('<h', int(8000 * math.sin(2 * math.pi * 1000 * i / rate)))
    out += b'\x00\x00' * int(rate * 1.8)
open(sys.argv[1], 'wb').write(out)
PY

printf '停\n现在几点了\n' > "$QUEUE"

cat > "$CONF" <<EOF
voice.log.level = debug
voice.audio.backend = file
voice.audio.uplink_file = $UP
voice.audio.downlink_file = $DOWN
voice.vad.threshold = 0.02
voice.vad.silence_ms = 500
voice.vad.min_speech_ms = 200
voice.vad.preroll_ms = 300
voice.kws.mode = engine
voice.kws.engine_cmd = $VOICE_DIR/mock/kws_mock.sh
voice.kws.followup_ms = 8000
voice.asr.cmd = $VOICE_DIR/mock/asr_mock.sh
voice.tts.cmd = $VOICE_DIR/mock/tts_mock.sh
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
    if grep -q "$1" "$LOG"; then echo "PASS: $2"; else echo "FAIL: $2"; fail=1; fi
}

check "唤醒命中(KWS)" "KWS 引擎唤醒"
check "robot.stop" "唤醒后快速命令"
check "已停车" "停车口播"
check "现在是十二点整" "LLM 回答口播"

if [ -s "$DOWN" ]; then
    echo "PASS: 下行 PCM $(stat -c%s "$DOWN") 字节"
else
    echo "FAIL: 下行 PCM 为空"
    fail=1
fi

echo "---- 关键日志 ----"
grep -E "唤醒|ASR:|快速命令|播报|状态:|LLM 完成" "$LOG" | head -30 || true
exit $fail
