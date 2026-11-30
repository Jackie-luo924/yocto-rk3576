#!/bin/sh
# KWS mock：消费约 0.3s PCM 后触发一次唤醒，随后持续消费
head -c 9600 /dev/stdin >/dev/null 2>&1
echo "WAKE 你好机器人 0.95"
cat >/dev/null 2>&1
