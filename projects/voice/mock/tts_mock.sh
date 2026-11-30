#!/bin/sh
# TTS mock：读取 stdin 文本，输出 16k/1ch/S16LE 静音 PCM
# 时长按字符数估算，用于验证链路与时序。
text=$(cat)
n=${#text}
ms=$((100 + n * 20))
[ "$ms" -gt 2000 ] && ms=2000
bytes=$((16000 * 2 * ms / 1000))
head -c "$bytes" /dev/zero
