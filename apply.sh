#!/usr/bin/env bash
# 把仓库中的改动覆盖回 SDK，仅用于重装 SDK / 换机器。
#
#   ./apply.sh            安全模式：SDK 中存在未采集的改动时拒绝执行
#   ./apply.sh --force    强制覆盖，被覆盖的文件自动备份到 .apply-backup/<时间>/
#   ./apply.sh -n         只预览，不写入
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ANDROID_SDK="${ANDROID_SDK:-$ROOT/../Android14}"
LINUX_SDK="${LINUX_SDK:-$ROOT/../rk3576_linux6.1.99_release-rkr5}"
ANDROID_SDK="$(realpath -m "$ANDROID_SDK")"
LINUX_SDK="$(realpath -m "$LINUX_SDK")"

DRY=0
FORCE=0
for a in "$@"; do
	case "$a" in
		-n|--dry-run) DRY=1 ;;
		--force)      FORCE=1 ;;
		-h|--help)    sed -n '2,7p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*)            echo "未知参数: $a" >&2; exit 1 ;;
	esac
done

TARGETS=("android:$ANDROID_SDK" "linux:$LINUX_SDK")

# 用校验和比较（忽略 mtime），找出“SDK 中已存在且内容与仓库不同”的文件
conflicts=()
for pair in "${TARGETS[@]}"; do
	name=${pair%%:*}
	sdk=${pair#*:}
	[ -d "$sdk" ] || { echo "警告：SDK 目录不存在，跳过：$sdk" >&2; continue; }
	out=$(rsync -aRrcn -i --ignore-missing-args \
		--files-from="$ROOT/files-$name.txt" "$ROOT/$name/" "$sdk/" || true)
	while IFS= read -r line; do
		case "$line" in
			'>f'*)
				p=$(printf '%s' "$line" | cut -c13-)
				[ -e "$sdk/$p" ] && conflicts+=("$sdk/$p")
				;;
		esac
	done <<< "$out"
done

if [ ${#conflicts[@]} -gt 0 ]; then
	echo "以下 SDK 文件与仓库不一致（可能是尚未采集的改动）："
	printf '  %s\n' "${conflicts[@]}"
	if [ "$FORCE" -ne 1 ]; then
		echo
		echo "已中止。请先执行 ./capture.sh 把改动采集进仓库；"
		echo "确认要丢弃 SDK 现有内容时，再加 --force（会自动备份被覆盖文件）。"
		exit 1
	fi
	echo "已指定 --force，继续覆盖。"
fi

if [ "$DRY" -eq 1 ]; then
	echo "[dry-run] 不写入"
	exit 0
fi

BK=()
if [ "$FORCE" -eq 1 ]; then
	BK=(--backup --backup-dir="$ROOT/.apply-backup/$(date +%Y%m%d-%H%M%S)")
fi

rsync -aRri "${BK[@]}" --ignore-missing-args --files-from="$ROOT/files-android.txt" \
	"$ROOT/android/" "$ANDROID_SDK/"
rsync -aRri "${BK[@]}" --ignore-missing-args --files-from="$ROOT/files-linux.txt" \
	"$ROOT/linux/" "$LINUX_SDK/"
