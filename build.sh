#!/usr/bin/env bash
# RK3576 统一编译入口。
# 默认直接编译 SDK（SDK 是工作区，改动在原始路径进行）；
# 需要把 rk3576-delta 的改动恢复回 SDK 时，加 --apply。
#
# 用法：
#   ./build.sh                # 默认 android，不改动 SDK
#   ./build.sh android        # 容器内编译 Android14（-J2）
#   ./build.sh linux          # 编译 Linux SDK
#   ./build.sh all            # 先 Android 再 Linux
#   ./build.sh --apply        # 编译前先把仓库覆盖回 SDK（重装/换机时）
#   ./build.sh -n             # 只预览 apply，不编译
#   ./build.sh --force        # 容器正在编译时强制重启（会中断当前构建）
#   ./build.sh linux -- -U    # -- 之后的参数透传给 Linux SDK 的 build.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORKSPACE="$(dirname "$ROOT")"
ANDROID_SDK="${ANDROID_SDK:-$WORKSPACE/Android14}"
LINUX_SDK="${LINUX_SDK:-$WORKSPACE/rk3576_linux6.1.99_release-rkr5}"
ANDROID_CONTAINER="${CONTAINER:-android14-build}"
RK_DEFCONFIG="${RK_DEFCONFIG:-rockchip_rk3576_ido_evb7608_v1_hdmi_defconfig}"

TARGET=android
DO_APPLY=0
DRY=0
FORCE=0
PASS=()

usage() {
	sed -n '2,14p' "$0" | sed 's/^# \{0,1\}//'
	exit "${1:-0}"
}

while [ $# -gt 0 ]; do
	case "$1" in
		android|linux|all) TARGET="$1" ;;
		-n|--dry-run)      DRY=1 ;;
		--apply)           DO_APPLY=1 ;;
		--force)           FORCE=1 ;;
		-h|--help)         usage 0 ;;
		--)                shift; PASS=("$@"); break ;;
		*)                 echo "未知参数: $1" >&2; usage 1 ;;
	esac
	shift
done

if [ "$DRY" -eq 1 ]; then
	"$ROOT/apply.sh" -n
	exit 0
fi

# 编译进行中不要动容器和源码树
if [ "$TARGET" = "android" ] || [ "$TARGET" = "all" ]; then
	if docker ps --format '{{.Names}}' 2>/dev/null | grep -qx "$ANDROID_CONTAINER"; then
		if [ "$FORCE" -ne 1 ]; then
			echo "错误：容器 $ANDROID_CONTAINER 正在运行（可能正在编译）。" >&2
			echo "      确认可以中断当前构建后，加 --force 重试；查看进度：docker logs -f $ANDROID_CONTAINER" >&2
			exit 1
		fi
		echo "警告：--force 将终止容器 $ANDROID_CONTAINER 中正在进行的构建" >&2
	fi
fi

if [ "$DO_APPLY" -eq 1 ]; then
	echo "== 应用 rk3576-delta 改动到 SDK（--apply）=="
	APPLY_ARGS=()
	[ "$FORCE" -eq 1 ] && APPLY_ARGS=(--force)
	"$ROOT/apply.sh" "${APPLY_ARGS[@]}"
fi

build_android() {
	[ ${#PASS[@]} -eq 0 ] || echo "提示：Android 构建忽略透传参数：${PASS[*]}" >&2
	echo "== 编译 Android14（容器 $ANDROID_CONTAINER，强制 -J2）=="
	CONTAINER="$ANDROID_CONTAINER" bash "$WORKSPACE/android-docker/run-build.sh"
	cat <<EOF

已启动后台编译，查看进度：
  docker logs -f $ANDROID_CONTAINER
产物：
  $ANDROID_SDK/rockdev/Image-rk3576_u/update.img
EOF
}

build_linux() {
	cd "$LINUX_SDK"
	if [ ! -f output/.config ]; then
		echo "== 首次编译：先加载板级 defconfig $RK_DEFCONFIG =="
		./build.sh "$RK_DEFCONFIG"
	fi
	echo "== 编译 Linux SDK =="
	./build.sh "${PASS[@]}"
	cat <<EOF

产物：
  $LINUX_SDK/output/firmware/update.img
EOF
}

case "$TARGET" in
	android) build_android ;;
	linux)   build_linux ;;
	all)     build_android; build_linux ;;
esac
