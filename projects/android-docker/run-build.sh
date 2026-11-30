#!/bin/bash
# RK3576 Android14 容器化编译启动脚本
set -euo pipefail

SDK_DIR=${SDK_DIR:-/home/jluo/yocto-rk3576/Android14}
IMAGE=${IMAGE:-rk3576-android14:22.04}
JOBS=${JOBS:-2}
# 强制约束：WSL 可用内存约 11.6GB，soong_build 常驻约 8.8GB。
# 并行度高于 2 会触发 swap 抖动，构建长时间无进展。
if [ "$JOBS" -gt 2 ]; then
  echo "警告：JOBS=$JOBS 超出安全值，已强制改为 2（见 docs/rk3576/GUIDE03 强制约束）" >&2
  JOBS=2
fi
CONTAINER=${CONTAINER:-android14-build}
LOG_DIR=/home/jluo/yocto-rk3576/android-docker/logs
CCACHE_DIR=/home/jluo/yocto-rk3576/.ccache-android

mkdir -p "$LOG_DIR" "$CCACHE_DIR"

docker rm -f "$CONTAINER" >/dev/null 2>&1 || true

docker run -d --name "$CONTAINER" --network host \
  -v "$SDK_DIR":/home/builder/android \
  -v "$CCACHE_DIR":/home/builder/.ccache \
  -v "$LOG_DIR":/logs \
  -w /home/builder/android \
  -e GOGC=40 -e GOMEMLIMIT=6GiB \
  "$IMAGE" bash -lc "set -o pipefail; export _JAVA_OPTIONS='-Xmx6g -XX:MaxMetaspaceSize=512m'; source build/envsetup.sh && lunch rk3576_u-userdebug && ./build.sh -UKAu -J${JOBS} 2>&1 | tee -a /logs/make.log; echo BUILD_EXIT=\$?"

echo "container: $CONTAINER"
echo "查看日志: docker logs -f $CONTAINER"
