# RK3576 Android14 Docker 编译环境使用指南

| 项目 | 内容 |
|---|---|
| 目标板卡 | IDO-EVB7608-V1（RK3576） |
| 编译宿主 | 当前 WSL2（Ubuntu 22.04.5 LTS，12 核 / 12 GB 内存上限 / 32 GB swap（E 盘）） |
| Docker 版本 | Docker Engine 29.9.3（overlay2，systemd cgroup v2） |
| 编译镜像 | `rk3576-android14:22.04`（基于 ubuntu:22.04） |
| SDK 路径（宿主） | `/home/jluo/yocto-rk3576/Android14` |
| SDK 路径（容器内） | `/home/builder/android`（bind mount） |
| 容器内用户 | `builder`（uid=1000，与宿主 `jluo` 一致） |
| ccache 目录（宿主） | `/home/jluo/yocto-rk3576/.ccache-android`（上限 50 GB） |
| 编译命令 | `lunch rk3576_u-userdebug` + `./build.sh -UKAu -J2`（并行度固定 `-J2`，见下方强制约束） |

> ## ⚠ 强制约束（必须遵守，否则构建会假死）
>
> 1. **并行度固定为 `-J2`**（脚本用 `JOBS=2`）。**禁止**使用 `-J4 / -J6 / -J8 / -J12`。
> 2. 启动前**必须**设置内存相关环境变量：
>    ```bash
>    export GOGC=40 GOMEMLIMIT=6GiB
>    export _JAVA_OPTIONS='-Xmx6g -XX:MaxMetaspaceSize=512m'
>    ```
> 3. **原因（实测）**：WSL 可用内存约 11.6 GB，而 `soong_build` 常驻约 8.8 GB。
>    并行度高时内存迅速耗尽，进程在 swap 里反复换入换出（`vmstat` 中 `si/so` 约 8/6 MB/s），
>    CPU 与磁盘都“看起来很忙”，但构建进度长时间不前进——曾出现单阶段卡 2.5 小时零进展。
>    加上 `-J2 + GOGC=40 + GOMEMLIMIT=6GiB` 后，同一套代码约 30 分钟即可完成全量构建。
> 4. 该约束对**全量编译和增量编译同样适用**，不要因为“只改了一个文件”就提高并行度。

相关文件：

- [Dockerfile](../../android-docker/Dockerfile) — 编译镜像定义
- [run-build.sh](../../android-docker/run-build.sh) — 后台一键编译脚本

---

## 1. 环境现状

已完成的准备工作（无需重复执行）：

1. 安装 Docker Engine（阿里云 docker-ce 源），`/etc/docker/daemon.json` 已配置镜像加速：
   `docker.m.daocloud.io`、`docker.1ms.run`、`docker.xuanyuan.me`；
2. 拉取 `ubuntu:22.04` 并构建编译镜像 `rk3576-android14:22.04`；
3. 镜像内已安装：AOSP Android 14 官方依赖（git/flex/bison/build-essential/libncurses5/lib32ncurses5-dev/xsltproc 等）
   与 Rockchip SDK 额外依赖（device-tree-compiler、u-boot-tools、swig、mtools、android-sdk-libsparse-utils、
   patchelf、chrpath、expect、liblz4-tool…），并额外安装 **python2**（u-boot 编译脚本强制要求）；
4. 当前用户 `jluo` 已加入 `docker` 组。

---

## 2. 进入编译环境

### 2.1 新开一个 WSL 终端（推荐）

新终端会自动带入 `docker` 组，可直接执行：

```bash
# 交互式进入容器（等价于“进入编译机”）
docker run --rm -it --network host \
  -v /home/jluo/yocto-rk3576/Android14:/home/builder/android \
  -v /home/jluo/yocto-rk3576/.ccache-android:/home/builder/.ccache \
  -w /home/builder/android \
  rk3576-android14:22.04 bash
```

进入后初始化编译环境：

```bash
source build/envsetup.sh
lunch rk3576_u-userdebug
```

看到 `TARGET_PRODUCT=rk3576_u`、`TARGET_BUILD_VARIANT=userdebug` 即配置成功。

### 2.2 在当前已有终端里（组权限未生效时）

若执行 `docker ps` 报 `permission denied ... /var/run/docker.sock`，先切换组或加 `sg docker`：

```bash
newgrp docker          # 一次性生效
# 或者每条命令前加：sg docker -c '<docker 命令>'
```

### 2.3 进入正在运行的编译容器

编译任务运行在后台容器 `android14-build` 中，可随时进入查看：

```bash
docker exec -it android14-build bash
# 容器内已处于 /home/builder/android，可直接 make/m/mm 等增量编译
```

---

## 3. 启动编译

### 3.1 一键全量编译（u-boot + kernel + Android + update.img）

```bash
docker rm -f android14-build 2>/dev/null

docker run -d --name android14-build --network host \
  -v /home/jluo/yocto-rk3576/Android14:/home/builder/android \
  -v /home/jluo/yocto-rk3576/.ccache-android:/home/builder/.ccache \
  -v /home/jluo/yocto-rk3576/android-docker/logs:/logs \
  -w /home/builder/android \
  -e GOGC=40 -e GOMEMLIMIT=6GiB \
  rk3576-android14:22.04 \
  bash -lc "set -o pipefail; export _JAVA_OPTIONS='-Xmx6g -XX:MaxMetaspaceSize=512m'; source build/envsetup.sh && lunch rk3576_u-userdebug && ./build.sh -UKAu -J2 2>&1 | tee -a /logs/make.log; echo BUILD_EXIT=\$?"
```

> 只改了 Android 侧、u-boot/kernel 已编过时，用 `-Au`（Android + update.img）即可，仍为 `-J2`：
> ```bash
> ./build.sh -Au -J2
> ```

或直接使用脚本（默认已是 `JOBS=2` + 内存限制）：

```bash
bash /home/jluo/yocto-rk3576/android-docker/run-build.sh
# 仅在明确知道风险时才覆盖：CONTAINER=android14-build-2 bash android-docker/run-build.sh
```

### 3.2 分步编译（进入容器后执行）

| 目的 | 命令 |
|---|---|
| 只编 u-boot | `./build.sh -U` |
| 只编 kernel | `./build.sh -K` |
| 只编 Android | `./build.sh -A -J2` 或 `make -j2` |
| Android 改完后打包镜像 | `./mkimage.sh` |
| 只打包 update.img | `./build.sh -u` |
| 全部（u-boot+kernel+android+打包） | `./build.sh -UKAu -J2` |

> `build.sh` 的参数含义：`-U` u-boot、`-K` kernel、`-A` android、`-u` 打包 update.img、`-J` 并行任务数。
> **并行度一律 `-J2`**（强制约束，见文首）。

---

## 4. 查看编译进度与日志

```bash
# 持续跟踪（Ctrl+C 只退出查看，不会中断编译）
docker logs -f android14-build

# 只看最新进度百分比
docker logs android14-build 2>&1 | tr '\r' '\n' | grep -E '^\[ *[0-9]+%' | tail -1

# 只看真正的错误
docker logs android14-build 2>&1 | grep -E '^FAILED:|^ninja: build stopped|^error:' | tail

# 容器运行状态（Up/Exited）
docker ps -a --filter name=android14-build
```

典型阶段顺序：u-boot → kernel-6.1（含外置 WiFi 驱动）→ Soong 分析 → Ninja 并行编译（约 16.5 万个目标）→ `mkimage.sh` 打包。

---

## 5. 编译产物

| 产物 | 路径（宿主） |
|---|---|
| 分区镜像 | `Android14/out/target/product/rk3576_u/`（`super.img`、`boot.img`、`vendor_boot.img`、`recovery.img`、`system.img`…） |
| 打包结果 | `Android14/rockdev/Image-rk3576_u/`（`update.img`、`MiniLoaderAll.bin`、`parameter.txt` 等） |
| u-boot | `Android14/u-boot/uboot.img` |
| kernel | `Android14/kernel-6.1/boot.img` |

整包升级用 `update.img`，救砖/分区烧写用 `MiniLoaderAll.bin`。烧录流程见 [GUIDE04-RK3576-镜像烧录指南](GUIDE04-RK3576-镜像烧录指南.md)。

---

## 6. 停止 / 重启 / 清理

```bash
# 停止并删除编译容器（out/ 与 ccache 均保留在宿主，不会丢）
docker rm -f android14-build

# 重新启动（增量编译，已编译目标直接复用）
bash /home/jluo/yocto-rk3576/android-docker/run-build.sh

# 清理 ccache
docker run --rm -v /home/jluo/yocto-rk3576/.ccache-android:/cc rk3576-android14:22.04 ccache -C

# 彻底重编（保留 ccache）
rm -rf /home/jluo/yocto-rk3576/Android14/out /home/jluo/yocto-rk3576/Android14/rockdev
```

---

## 7. 资源与常见问题

| 现象 | 原因 | 处理 |
|---|---|---|
| `ERROR: No python2` / `Build uboot failed!` | u-boot 2017 的 `make.sh` 强制使用 python2 | 镜像已内置 python2；如需重建镜像勿删该包 |
| `docker: permission denied ... docker.sock` | 当前终端未加载 docker 组 | `newgrp docker` 或 `sg docker -c '...'` |
| 编译卡在 Soong 分析、swap 抖动（`vmstat` 的 si/so 持续非零） | 并行度过高，soong_build 约 8.8 GB 常驻内存把 11.6 GB 撑满，进程在 swap 里反复换入换出 | **强制** `-J2` + `GOGC=40` + `GOMEMLIMIT=6GiB` + `_JAVA_OPTIONS='-Xmx6g'`；实测 30 分钟内完成，切勿用 `-J8` |
| 编译被 Killed（OOM） | 并行度过高 | 降到 `JOBS=2` 重新启动，out/ 增量复用 |
| 拉镜像超时 | Docker Hub 不可直连 | 使用已配置的 registry-mirrors，或 `docker pull docker.m.daocloud.io/library/ubuntu:22.04` |
| 产物属主是 root | 容器未按 uid 1000 运行 | 本镜像默认 `builder`（uid 1000），不要以 root 用户执行编译 |

swap 配置（必读）：

```ini
# C:\Users\<user>\.wslconfig
[wsl2]
memory=12GB
swap=32GB
swapFile=E:\\wsl\\swap.vhdx     # swap 必须放在 E 盘，不要占用 C 盘
```

修改后执行 `wsl --shutdown` 再重新进入 WSL，用 `free -h` 确认 `Swap: 32Gi`。
swap 只用于兜底，**不能替代 `-J2`**：swap 抖动时构建会长时间假死。

---

## 8. 镜像维护

修改 [Dockerfile](../../android-docker/Dockerfile) 后重新构建（`--network host` 使 apt 走宿主网络）：

```bash
cd /home/jluo/yocto-rk3576/android-docker
docker build --network host -t rk3576-android14:22.04 .

# 验证镜像内工具链
docker run --rm rk3576-android14:22.04 bash -lc \
  'gcc --version | head -1; java -version 2>&1 | head -1; python2 --version; python3 --version'
```

> 注意：`ubuntu:22.04` 基础镜像内没有 `ca-certificates`，因此 Dockerfile 中 apt 源必须用 `http://`，
> 用 `https://` 会导致 `apt-get update` 全部 `Ign` 失败。
