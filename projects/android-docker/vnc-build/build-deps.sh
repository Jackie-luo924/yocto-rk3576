#!/bin/bash
# 交叉编译 rkvnc 依赖（aarch64 静态）：zlib + libvncserver
# 用法（在容器 rk3576-vncbuild:22.04 内执行）：
#   docker run --rm --network host -v $PWD:/work -w /work rk3576-vncbuild:22.04 bash build-deps.sh
set -e
CC_TARGET=aarch64-linux-gnu-gcc
PREFIX=/work/out

rm -rf /work/src /work/out
mkdir -p /work/src
tar -xzf /work/zlib.tar.gz -C /work/src
tar -xzf /work/vnc.tar.gz -C /work/src

echo "=== zlib ==="
cd /work/src/zlib-1.3.1
CC=$CC_TARGET CFLAGS="-O2 -fPIC" ./configure --static --prefix=$PREFIX >/dev/null
make -j4 >/dev/null
make install >/dev/null
ls -l $PREFIX/lib/libz.a

echo "=== libvncserver ==="
cd /work/src/libvncserver-LibVNCServer-0.9.14
mkdir -p build && cd build
cmake .. \
  -DCMAKE_C_COMPILER=$CC_TARGET \
  -DCMAKE_INSTALL_PREFIX=$PREFIX \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_SHARED_LIBS=OFF \
  -DLIBVNCSERVER_BUILD_EXAMPLES=OFF \
  -DLIBVNCSERVER_INSTALL_EXAMPLES=OFF \
  -DLIBVNCSERVER_WITH_WEBSOCKETS=OFF \
  -DWITH_ZLIB=ON \
  -DWITH_JPEG=OFF \
  -DWITH_PNG=OFF \
  -DWITH_LZO=OFF \
  -DWITH_OPENSSL=OFF \
  -DWITH_GCRYPT=OFF \
  -DWITH_SYSTEMD=OFF \
  -DZLIB_INCLUDE_DIR=$PREFIX/include \
  -DZLIB_LIBRARY=$PREFIX/lib/libz.a \
  >/tmp/vnc-cmake.log 2>&1 || { tail -40 /tmp/vnc-cmake.log; exit 1; }
make -j4 >/tmp/vnc-make.log 2>&1 || { tail -40 /tmp/vnc-make.log; exit 1; }
cp libvncserver/libvncserver.a $PREFIX/lib/ 2>/dev/null || find . -name 'libvncserver.a' -exec cp {} $PREFIX/lib/ \;
ls -l $PREFIX/lib/libvncserver.a

echo "=== 安装头文件 ==="
mkdir -p $PREFIX/include/rfb
cp /work/src/libvncserver-LibVNCServer-0.9.14/rfb/*.h $PREFIX/include/rfb/
cp /work/src/libvncserver-LibVNCServer-0.9.14/build/rfb/rfbconfig.h $PREFIX/include/rfb/
rm -f $PREFIX/include/rfb/rfbconfig.h.cmakein
ls $PREFIX/include/rfb | head
echo "=== done ==="
