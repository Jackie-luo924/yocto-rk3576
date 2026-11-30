#!/bin/bash
# eavb_agent + libavtp 交叉编译脚本（RK3576 Android 14, aarch64）
# 复用 AOSP prebuilt clang + out/soong/ndk/sysroot，无需独立 NDK
set -euo pipefail

SDK_DIR=${SDK_DIR:-/home/jluo/yocto-rk3576/Android14}
EAVB_DIR=$(cd "$(dirname "$0")" && pwd)
SRC_DIR=$EAVB_DIR/eavb_agent
LIBAVTP=$EAVB_DIR/libavtp
OUT_DIR=$EAVB_DIR/out
API=${API:-34}

CLANG=$SDK_DIR/prebuilts/clang/host/linux-x86/clang-r487747c/bin/clang
AR=$SDK_DIR/prebuilts/clang/host/linux-x86/clang-r487747c/bin/llvm-ar
SYSROOT=$SDK_DIR/out/soong/ndk/sysroot

if [ ! -x "$CLANG" ]; then echo "ERROR: clang not found at $CLANG" >&2; exit 1; fi
if [ ! -d "$SYSROOT/usr/include" ]; then echo "ERROR: sysroot not found at $SYSROOT" >&2; exit 1; fi
if [ ! -d "$LIBAVTP/include" ]; then echo "ERROR: libavtp not found at $LIBAVTP (先克隆源码)" >&2; exit 1; fi

# 确保 sysroot 含 crt 启动对象（AOSP Soong sysroot 默认不含，从 bionic 构建产物取）
APIDIR=$SYSROOT/usr/lib/aarch64-linux-android/$API
BIONIC=$SDK_DIR/out/soong/.intermediates/bionic/libc
if [ ! -e "$APIDIR/crtbegin_dynamic.o" ]; then
    echo "补全 crt 启动对象到 sysroot..."
    for f in crtbegin_dynamic.o crtbegin_static.o crtbegin_so.o crtend_android.o crtend_so.o; do
        name=${f%.o}
        src=$(find "$BIONIC/$name" -path "*arm64*" -name "$f" 2>/dev/null | grep -v apex | head -1)
        [ -n "$src" ] && ln -sf "$src" "$APIDIR/$f"
    done
fi

TARGET=aarch64-linux-android$API
CFLAGS="--target=$TARGET --sysroot=$SYSROOT -O2 -Wall -fPIC"

mkdir -p "$OUT_DIR" "$OUT_DIR/avtp_obj"

# 1. 编译 libavtp 静态库（AAF 相关 3 个源文件）
echo "==> 编译 libavtp 静态库..."
for f in avtp avtp_aaf avtp_stream; do
    $CLANG $CFLAGS -I"$LIBAVTP/include" -I"$LIBAVTP/src" \
        -c "$LIBAVTP/src/$f.c" -o "$OUT_DIR/avtp_obj/$f.o"
done
$AR rcs "$OUT_DIR/libavtp.a" \
    "$OUT_DIR/avtp_obj/avtp.o" "$OUT_DIR/avtp_obj/avtp_aaf.o" "$OUT_DIR/avtp_obj/avtp_stream.o"
echo "    -> $OUT_DIR/libavtp.a"

# 2. 编译 eavb_agent 并链接 libavtp
echo "==> 编译 eavb_agent ($TARGET)..."
$CLANG --target=$TARGET --sysroot=$SYSROOT -O2 -Wall -Wextra \
    -I"$LIBAVTP/include" \
    -o "$OUT_DIR/eavb_agent" \
    "$SRC_DIR/eavb_agent.c" \
    "$OUT_DIR/libavtp.a"

echo "==> OK -> $OUT_DIR/eavb_agent"
file "$OUT_DIR/eavb_agent"
ls -la "$OUT_DIR/eavb_agent"
