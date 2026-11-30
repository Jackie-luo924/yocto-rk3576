#!/usr/bin/env bash
# 把 SDK 中已修改的文件采集回本仓库
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ANDROID_SDK="${ANDROID_SDK:-$ROOT/../Android14}"
LINUX_SDK="${LINUX_SDK:-$ROOT/../rk3576_linux6.1.99_release-rkr5}"

rsync -aRr --ignore-missing-args \
	--exclude='hardware/rockchip/rk1820/firmware_update/' \
	--files-from="$ROOT/files-android.txt" "$ANDROID_SDK/" "$ROOT/android/"
rsync -aRr --ignore-missing-args --files-from="$ROOT/files-linux.txt" \
	"$LINUX_SDK/" "$ROOT/linux/"

git -C "$ROOT" status --short
