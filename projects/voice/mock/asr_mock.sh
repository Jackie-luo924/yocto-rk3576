#!/bin/sh
# ASR mock：读取 stdin 的 WAV，按队列文件依次输出识别文本
# 环境变量：
#   VOICE_MOCK_ASR_FILE   文本队列文件（默认 /tmp/voice_mock_asr.txt），每行一条
#   VOICE_MOCK_ASR_ALWAYS 队列为空时的固定输出
cat > /dev/null 2>&1

QUEUE="${VOICE_MOCK_ASR_FILE:-/tmp/voice_mock_asr.txt}"
line=""

if [ -f "$QUEUE" ]; then
    line=$(head -n 1 "$QUEUE" 2>/dev/null)
    if [ -n "$line" ]; then
        tail -n +2 "$QUEUE" > "$QUEUE.tmp.$$" 2>/dev/null && mv "$QUEUE.tmp.$$" "$QUEUE"
    fi
fi

if [ -z "$line" ]; then
    line="${VOICE_MOCK_ASR_ALWAYS:-你好机器人}"
fi

printf '%s\n' "$line"
