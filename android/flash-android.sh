#!/bin/bash
# RK3576 / IDO-EVB7608-V1 Android14 一键整包烧录脚本
#
# 用法：
#   ./flash-android.sh              # 自动选 rockdev/Image-rk3576_u 下最新的整包 img，校验 MD5 后烧录并复位
#   ./flash-android.sh -e           # 先擦除（ef）再烧录，适用于残留 GPT/misc 导致起不来的情况
#   ./flash-android.sh -i <img>     # 指定整包镜像
#   ./flash-android.sh -y           # 跳过确认
#
# 前置条件：设备已进入 Loader 或 MaskROM 模式，且已直通到当前系统（WSL 需 usbipd 转发 Rockusb 设备）。
set -euo pipefail

SDK_DIR=$(cd "$(dirname "$(realpath "$0")")" && pwd)
IMG_DIR=${IMG_DIR:-$SDK_DIR/rockdev/Image-rk3576_u}
ERASE=0
ASSUME_YES=0
IMAGE=""

usage() {
    sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'
    exit "${1:-0}"
}

while [ $# -gt 0 ]; do
    case "$1" in
        -e|--erase)  ERASE=1 ;;
        -y|--yes)    ASSUME_YES=1 ;;
        -i|--image)  IMAGE="$2"; shift ;;
        -h|--help)   usage 0 ;;
        *) echo "未知参数: $1"; usage 1 ;;
    esac
    shift
done

# 选择 upgrade_tool：环境变量 > SDK 自带 rkbin > Android 工具目录 > Linux SDK rkbin > PATH
TOOL=""
for c in \
    "${UPGRADE_TOOL:-}" \
    "$SDK_DIR/rkbin/tools/upgrade_tool" \
    "$SDK_DIR/tools/linux/Linux_Upgrade_Tool/Linux_Upgrade_Tool/upgrade_tool" \
    "$SDK_DIR/../rk3576_linux6.1.99_release-rkr5/rkbin/tools/upgrade_tool" \
    "$(command -v upgrade_tool 2>/dev/null || true)"; do
    if [ -n "$c" ] && [ -x "$c" ]; then TOOL="$c"; break; fi
done
[ -n "$TOOL" ] || { echo "未找到 upgrade_tool，请检查 SDK 或将其加入 PATH（也可用 UPGRADE_TOOL=/path/to/upgrade_tool 指定）"; exit 1; }

# 共享目录（VMware hgfs / VirtualBox vboxsf）可能 noexec，执行失败时复制到本地再运行
if ! "$TOOL" -V >/dev/null 2>&1; then
    cp -f "$TOOL" /tmp/upgrade_tool && chmod +x /tmp/upgrade_tool && TOOL=/tmp/upgrade_tool
fi

# 自动选择最新的整包镜像（update.img 优先，其次厂商命名的整包 img）
if [ -z "$IMAGE" ]; then
    IMAGE=$(ls -t "$IMG_DIR"/update.img "$IMG_DIR"/IDO_EVB*_Android*.img 2>/dev/null | head -1 || true)
fi
[ -n "$IMAGE" ] && [ -f "$IMAGE" ] || { echo "未找到整包镜像，请先编译或用 -i 指定"; exit 1; }

# 如存在同名 .md5 则校验
if [ -f "${IMAGE}.md5" ]; then
    echo "== 校验 MD5 =="
    (cd "$(dirname "$IMAGE")" && md5sum -c "$(basename "${IMAGE}").md5")
fi

echo "工具: $TOOL"
echo "镜像: $IMAGE ($(du -h "$IMAGE" | cut -f1))"
if [ "$ASSUME_YES" -ne 1 ]; then
    read -r -p "确认烧录？设备需处于 Loader/MaskROM 模式 [y/N] " ans
    case "$ans" in y|Y|yes|YES) ;; *) echo "已取消"; exit 0 ;; esac
fi

# 需要 root（upgrade_tool 访问 USB）
if [ "$(id -u)" -ne 0 ]; then
    echo "== 需要 root 权限，切换到 sudo =="
    exec sudo -E "$0" ${ERASE:+-e} ${ASSUME_YES:+-y} -i "$IMAGE"
fi

echo "== 检查设备 =="
LD_OUT=$("$TOOL" ld 2>&1 || true)
echo "$LD_OUT"
if echo "$LD_OUT" | grep -qE "connected\(0\)|No found any rockusb"; then
    echo "未识别到设备。请确认："
    echo "  1) 设备已进入 Loader（按住 REC 上电）或 MaskROM 模式；"
    echo "  2) USB 已直通到当前系统（VMware: 虚拟机→可移动设备→连接）；"
    echo "  3) 使用 Type-C 数据线接板子 J8 OTG 口，且 12V 供电正常；"
    echo "  4) udev 规则已配置（/etc/udev/rules.d/99-rockchip.rules）"
    exit 1
fi

# MaskROM 模式下 uf 会失败，需先用 db 下载 loader（MiniLoaderAll.bin），设备随后切到 Loader 模式
# 注意：PID 0x350e 是 u-boot 的 rockusb gadget（实为 Loader 模式），upgrade_tool 会误报 Maskrom，
# 这种情况不需要 db，直接 uf 即可
if echo "$LD_OUT" | grep -q "Mode=Maskrom" && ! echo "$LD_OUT" | grep -qi "Pid=0x350e"; then
    LOADER="$IMG_DIR/MiniLoaderAll.bin"
    [ -f "$LOADER" ] || LOADER=$(ls -t "$IMG_DIR"/*MiniLoaderAll*.bin 2>/dev/null | head -1 || true)
    [ -n "$LOADER" ] && [ -f "$LOADER" ] || { echo "未找到 MiniLoaderAll.bin，无法在 MaskROM 下烧录"; exit 1; }
    echo "== 设备处于 MaskROM，先下载 loader: $LOADER =="
    # 共享目录下 upgrade_tool 打开 loader 会失败（Open loader failed），先复制到本地
    case "$LOADER" in
        /mnt/hgfs/*|/media/sf_*|/mnt/c/*)
            cp -f "$LOADER" /tmp/MiniLoaderAll.bin && chmod 644 /tmp/MiniLoaderAll.bin
            LOADER=/tmp/MiniLoaderAll.bin
            ;;
    esac
    "$TOOL" db "$LOADER"
    sleep 3
    "$TOOL" ld
fi

# 镜像位于共享目录（VMware hgfs / vboxsf / 9p）时先拷到本地，避免大文件读取失败
case "$IMAGE" in
    /mnt/hgfs/*|/media/sf_*|/mnt/c/*)
        LOCAL_IMG=/tmp/$(basename "$IMAGE")
        if [ ! -f "$LOCAL_IMG" ] || [ "$(stat -c%s "$IMAGE")" != "$(stat -c%s "$LOCAL_IMG")" ]; then
            echo "== 镜像在共享目录，复制到本地 $LOCAL_IMG（约 $(du -h "$IMAGE" | cut -f1)）=="
            cp -f "$IMAGE" "$LOCAL_IMG"
        fi
        IMAGE=$LOCAL_IMG
        ;;
esac

if [ "$ERASE" -eq 1 ]; then
    echo "== 擦除已有固件/GPT =="
    "$TOOL" ef
    sleep 2
fi

echo "== 烧录整包 =="
"$TOOL" uf "$IMAGE"

echo "== 复位重启 =="
"$TOOL" rd
echo "烧录完成。串口 1500000 8N1 查看启动日志，或用 adb devices 验证。"
