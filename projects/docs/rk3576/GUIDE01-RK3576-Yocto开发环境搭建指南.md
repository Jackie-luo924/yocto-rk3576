# RK3576 Linux Yocto 开发环境搭建指南

| 项目 | 内容 |
|---|---|
| 目标芯片 | Rockchip RK3576（官方 SDK + EVB 评估板） |
| 编译宿主 | 当前 VMware 虚拟机：Ubuntu 22.04.5 LTS（内核 6.8.0-138） |
| 工作区 | `/home/jluo/yocto-rk3576`（ext4，`/dev/sda3`） |
| SDK 来源 | 本地离线包 `rk3576_linux6.1.99_release-rkr5`（IDO-EVB7608，内含 `yocto/`） |
| 文档版本 | v1.6 |
| 更新日期 | 2026-11-07 |

> v1.1 变更：开发环境改为在现有 VMware 虚拟机内**直接搭建**。取消 Windows + WSL2 方案，取消 E 盘虚拟磁盘迁移与网络盘（`Y:`）中转，所有源码、编译产物、归档均落在本机 ext4 上。
>
> v1.2 变更：资源扩容方案暂缓，**确定按现有 2 vCPU / 7.7GB 内存继续**，并行度统一 `-j2`；swap 已扩至 8GB，依赖与 repo 已就绪。
>
> v1.3 变更：改用本地离线 SDK `rk3576_linux6.1.99_release-rkr5`（IDO-EVB7608）；修复解压不完整导致的 22 万文件缺失；补充官方 `build.sh` → `menuconfig` 选 Yocto 的实际构建流程。
>
> v1.4 变更：P3 已验证——defconfig 已切到 `ido_evb7608_v1_hdmi`，`RK_ROOTFS_SYSTEM=yocto`，bitbake 解析通过；补齐 10 个本地 git 仓库；记录 uninative 下载阻塞及两条处理路径。
>
> v1.5 变更：目录结构与实际对齐——SDK 位于 `~/yocto-rk3576/` 下，下载缓存为 `yocto/packages`（`DL_DIR`），sstate 为 `yocto/build/sstate-cache`，不再使用 `~/yocto-cache`；串口波特率统一为 1500000。
>
> v1.6 变更：方案一次定稿——新增 3.3 关键决策表；所有产物/归档统一收进 `~/yocto-rk3576`；阶段表加状态列；删除 repo 安装步骤与 `~/rk3576-artifacts`、`~/yocto-cache` 等未采用路径。

---

## 1. 目标与范围

在当前这台 VMware 虚拟机（Ubuntu 22.04.5）上，搭建成可编译、可烧录、可迭代的 RK3576 Yocto 开发环境，完成以下闭环：

1. 拉取 Rockchip 官方 Linux SDK（Yocto 构建体系）；
2. 编译出可烧录镜像（`update.img` / `.wic`）；
3. 烧录到 RK3576 EVB 并通过串口验证启动；
4. 支持后续自定义 layer、设备树与内核配置的增量开发。

不在本阶段范围：量产签名、OTA 升级服务、Android SDK、NPU 模型部署。

不需要做的事：不迁移 WSL 虚拟磁盘，不使用 E 盘，不把工作区放在 SMB / VMware 共享目录。

---

## 2. 环境现状体检

以下为本机实测数据，是后续所有设计的依据。

| 检查项 | 实测结果 | 结论 |
|---|---|---|
| 虚拟化平台 | VMware，Ubuntu 22.04.5 LTS，内核 6.8.0-138-generic | 满足 Yocto 宿主版本要求 |
| 根分区 | `/dev/sda3` ext4，491GB，已用 23GB，**可用 444GB** | 可覆盖 150–250GB 编译预算，无需扩盘 |
| CPU | 2 vCPU（宿主 i7-10750H） | 性能瓶颈，**已确定按 2 vCPU 继续**，并行度锁 `-j2` |
| 内存 | 7.7GB 物理 + 8GB swap（`/swapfile`，已扩容） | 偏紧，靠 swap + `-j2` 兜底；扩内存列为可选优化 |
| 已具备工具 | P1 已装齐：gcc 11.4、make 4.3、git 2.34、git-lfs 3.0.2、bison、flex、chrpath、diffstat、lz4、cpio、zstd、rsync、bc、curl、python3 3.10.12 及 python3-git/jinja2/pexpect/subunit/pip | 构建依赖满足 |
| repo 工具 | `~/bin/repo` launcher 2.71（TUNA 镜像） | 已安装，离线方案下未使用 |
| 网络 | `github.com` 200、`gitlab.com` 301、`mirrors.tuna.tsinghua.edu.cn` 200，`git ls-remote` 实测可克隆公共仓库 | 网络已通，无需代理 |
| SDK 可达性 | 公网 manifests 均不可用（GitHub 404 / Gitee 403 / GitLab 需账号）；已改用本地离线包 | 无需联网拉源码 |
| 源码完整性 | `rk3576_linux6.1.99_release-rkr5` 解压不完整（缺 221,380 个已跟踪文件），已由 `git checkout -- .` 从本地 `.git` 恢复，现 43GB、`git status` 干净 | 可正常编译 |
| 共享目录 | 未挂载 `/mnt/hgfs` 等共享路径 | 镜像交付走 scp / U 盘 / 手动共享 |
| 家目录 | 已有约 2.2GB 离线包（jetson 镜像 tar.gz） | 空间无压力，可保留 |

> 结论：环境、依赖、离线 SDK 均已就绪，可进入 P3 配置构建系统。

---

## 3. 目标架构

```mermaid
flowchart LR
    subgraph VM["VMware 虚拟机 Ubuntu 22.04.5（ext4 491GB）"]
        S["rk3576_linux6.1.99_release-rkr5<br/>SDK 工作区（43GB）"]
        C[".../yocto/packages<br/>DL_DIR"]
        B["yocto/build/tmp<br/>编译中间产物"]
        D["output/firmware + yocto deploy<br/>update.img / boot.img / rootfs"]
        A["~/yocto-rk3576/artifacts/<日期><br/>镜像与日志归档"]
        S --> B
        C -. 复用缓存 .-> B
        B --> D
        D --> A
    end

    NET["tuna 镜像 / 宿主代理 / 离线 SDK 包"] --> S
    A -->|"USB 直通 dd / scp / U 盘"| BURN["SD 卡写入 或 Windows RKDevTool"]
    BURN --> BOARD["RK3576 EVB"]
    BOARD -->|"串口 1500000 8N1（USB 直通）"| TERM["minicom / picocom / MobaXterm"]
```

### 3.1 存储分层原则

| 用途 | 位置 | 说明 |
|---|---|---|
| 源码工作区 | `~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5` | 必须在本地 ext4 |
| 编译输出 | `.../yocto/build/tmp` | 频繁小文件读写，必须在 ext4 |
| 下载缓存（`DL_DIR`） | `.../yocto/packages` | SDK 默认 `DL_DIR = ${TOPDIR}/packages`，当前 102MB |
| sstate 缓存 | `.../yocto/build/sstate-cache` | 由 `SSTATE_DIR` 默认值决定 |
| 镜像归档 | `~/yocto-rk3576/artifacts/<日期>/` | P6 归档时创建，统一放在工作区内 |
| 文档与脚本 | `/home/jluo/yocto-rk3576` | 当前目录 |

不使用 `/mnt/*`、SMB 网络盘或 VMware 共享文件夹作为编译区：无符号链接与 xattr 语义，且性能极差，会导致 bitbake 失败。

### 3.2 目录规划

```
~/yocto-rk3576/
├── docs/
│   └── rk3576/
│       ├── GUIDE01-RK3576-Yocto开发环境搭建指南.md   # 本文档
│       └── GUIDE04-RK3576-镜像烧录指南.md
├── rk3576_linux6.1.99_release-rkr5.tar.gz   # 原始离线包（16.9GB，建议保留）
└── rk3576_linux6.1.99_release-rkr5/         # SDK 工作区（43GB）
    ├── yocto/                               # poky scarthgap + meta-rockchip
    ├── yocto/build/conf/                    # bblayers.conf / local.conf / site.conf
    ├── yocto/build/tmp/                     # 编译输出
    ├── yocto/build/sstate-cache/            # sstate 缓存
    ├── yocto/packages/                      # DL_DIR 下载缓存
    ├── device/rockchip/rk3576/              # IDO-EVB7608 板级 defconfig
    ├── kernel-6.1/、u-boot/、rkbin/、tools/、external/
    └── output/
        ├── firmware/                        # update.img、boot.img、rootfs.img、parameter.txt
        └── yocto/                           # rootfs.ext4 等 Yocto 产物

~/yocto-rk3576/artifacts/<日期>/             # P6 归档：镜像 + 配置 + 日志 + sha256
```

### 3.3 关键决策（已定，不再反复）

| 决策 | 结论 | 原因 |
|---|---|---|
| 源码获取 | 厂商离线包，不用 repo | 公网 manifests 全部不可用 |
| SDK 位置 | `~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5` | 目录名由 tar 固定，随工作区一起管理 |
| 缓存位置 | SDK 内部：`yocto/packages`、`yocto/build/sstate-cache` | `build.sh` 会重写 `local.conf`，重定向得不偿失 |
| 子项目 git | kernel/tools/rkbin/external/* 本地 `git init` | Yocto 用 `git://.../${AUTOREV}` 取本地源码 |
| uninative | 禁用（`site.conf`） | `downloads.yoctoproject.org` 不可达，宿主 glibc 2.35 满足要求 |
| 并行度 | `BB_NUMBER_THREADS=2`、`PARALLEL_MAKE=-j2` | 固定 2 vCPU，不扩容 |
| 网络校验 | `RK_NETWORK_CHECK` 关闭 | Google 不可达，会误中断构建 |
| 烧录方式 | 整包 `update.img`（RKDevTool / upgrade_tool） | 分区表与 loader 自动处理，最不易出错 |
| 串口 | 1500000 8N1 | RK3576 调试串口默认值 |

---

## 4. 阶段计划

| 阶段 | 内容 | 验收标志 | 状态 |
|---|---|---|---|
| P0 | 虚拟机资源与 swap 调优 | `nproc` / `free -h` / `df -h /` 达标 | 已完成 |
| P1 | 主机依赖工具 | `bitbake --version`、`git lfs version` 正常 | 已完成 |
| P2 | 源码就绪 | 离线包解压完整、`git status` 干净 | 已完成 |
| P3 | 构建系统就绪 | bitbake 解析通过、MACHINE 正确 | 已完成 |
| P4 | 首次全量编译 | `output/firmware/update.img` | **进行中** |
| P5 | 烧录与板端验证 | 串口启动至登录 | 待 P4 |
| P6 | 归档与增量迭代 | `artifacts/<日期>/` 含镜像+sha256 | 未开始 |

---

### P0 虚拟机资源确认与调优（已完成：swap 8GB）

#### 步骤 1：扩容 vCPU 与内存（可选，本次不执行）

> 已决定按现有 2 vCPU / 7.7GB 继续，本节仅作为后续提速的备选，不影响后续阶段。

关闭虚拟机后，在 VMware「设置 → 处理器 / 内存」中调整并开机：

- 处理器：2 → **6–8**（宿主 i7-10750H 为 6 核 12 线程，不要占满）；
- 内存：7.7GB → **12GB**（宿主约 16GB，留 4GB 给 Windows，不要再高）；
- 磁盘：491GB 现有容量够用，**不需要扩容**；
- 勾选 USB 控制器（USB 3.1），后续烧录 OTG 与 USB 串口都要靠直通。

> 不扩容也能编译，但 2 vCPU 下 bitbake 只能 `-j2`，首次全量构建会非常慢，且更容易因内存不足触发 OOM。

#### 步骤 2：扩大 swap（已完成）

执行前 `/swapfile` 仅 2GB，已重建为 8GB：

```bash
sudo swapoff /swapfile
sudo rm -f /swapfile
sudo fallocate -l 8G /swapfile
sudo chmod 600 /swapfile
sudo mkswap /swapfile
sudo swapon /swapfile
grep -q '^/swapfile' /etc/fstab || echo '/swapfile none swap sw 0 0' | sudo tee -a /etc/fstab
```

可选：降低换出倾向，减少编译抖动。

```bash
echo 'vm.swappiness=10' | sudo tee /etc/sysctl.d/99-swappiness.conf
sudo sysctl --system
```

#### 验收

```bash
nproc                  # 2（本次不扩容）
free -h                # 内存 7.7GB，swap 8GB
df -h /                # 可用 ≥ 400GB
swapon --show          # /swapfile 8G 生效
```

---

### P1 主机依赖与工具链（已完成）

以下命令已在本机执行完毕，保留作为重建参考（`sudo` 需要密码）：

```bash
sudo apt update && sudo apt install -y \
  build-essential chrpath cpio curl debianutils diffstat file gawk gcc git git-lfs \
  iputils-ping libacl1 lz4 locales python3 python3-git python3-jinja2 \
  python3-pexpect python3-pip python3-subunit socat texinfo unzip wget \
  xz-utils zstd libpam0g-dev rsync bc bison flex
```

```bash
git config --global user.name  "jluo"                      # 按需修改
git config --global user.email "jluo@yocto-rk3576.local"   # 按需修改
git config --global http.postBuffer 524288000
git config --global http.lowSpeedLimit 0
git config --global http.lowSpeedTime 600
```

> 实测 `libpam0g-dev` 已随本批安装完成，weston 编译不会再因缺 PAM 失败。

#### 验收

```bash
bitbake --version
git lfs version
locale -a | grep en_US.utf8
python3 -c "import jinja2, pexpect, git; print('py deps ok')"
```

---

### P2 源码获取（已完成：本地离线包）

#### SDK 位置与版本

| 项 | 值 |
|---|---|
| 源码目录 | `/home/jluo/yocto-rk3576/rk3576_linux6.1.99_release-rkr5` |
| 原始包 | 同目录 `rk3576_linux6.1.99_release-rkr5.tar.gz`（16.9GB） |
| git 基线 | 单提交 `004b238d5 Release ido-evb7608 v1.0`，`.git` 约 16GB |
| 板卡/厂商 | IDO-EVB7608（`device/rockchip/rk3576/*ido_evb7608*`，HDMI/eDP/LVDS/MIPI 四种显示配置） |
| Yocto MACHINE | `rockchip-rk3576-evb`（`yocto/meta-rockchip/conf/machine/rockchip-rk3576-evb.conf`） |
| Yocto 版本 | poky **scarthgap**，含 meta-rockchip / meta-openembedded / meta-clang / meta-browser |

#### 解压不完整时的恢复

解压后若发现目录缺失（本次缺 `app`、`debian`、`prebuilts`、`rkbin`、`yocto` 等），可用本地 git 对象直接还原，无需网络：

```bash
cd ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
git status --porcelain | grep -v '^ D'     # 确认为空：只有缺失文件，无本地修改
git checkout -- .                          # 恢复全部缺失文件
git status --porcelain                     # 应为空
```

> `yocto/` 在 git 中是普通目录树（13436 个文件，约 60MB），并未被删除；`git checkout -- yocto` 可单独恢复。

#### 验收

```bash
SDK=~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
cd $SDK && git status --porcelain | wc -l   # 应为 0
du -sh $SDK                                 # 约 43GB
ls $SDK/yocto/poky/oe-init-build-env        # 存在
df -h /                                     # 剩余 ≥ 300GB
```

---

### P3 构建系统就绪

建议先用官方 `build.sh` 生成 `local.conf` 并跑通，再切原生 bitbake 做增量。

#### 入口一：官方 build.sh（推荐先走）

```bash
SDK=~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
cd $SDK

./build.sh lunch        # 选 rockchip_rk3576_ido_evb7608_v1_hdmi_defconfig（四种显示配置按板卡选）
./build.sh menuconfig   # Root filesystem → default rootfs system → Yocto；MACHINE 默认 rockchip-rk3576-evb
./build.sh              # 全量编译并打包，产物在 output/
```

`build.sh` 会调用 `device/rockchip/common/scripts/mk-rootfs.sh` 的 `build_yocto()`，自动生成 `yocto/build/conf/local.conf`（内容为 `include include/rksdk.conf` 及 kernel/rkbin/u-boot 等覆盖项）。

#### 入口二：Yocto 原生

```bash
SDK=~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
cd $SDK/yocto
source oe-init-build-env build
bitbake core-image-minimal
```

> 原生入口要求 `yocto/build/conf/local.conf` 已存在。全新解压的 SDK 只有 `bblayers.conf`，没有 `local.conf`，需先跑一次 `./build.sh` 生成，或手工创建并写入 `MACHINE = "rockchip-rk3576-evb"`。

#### 关键配置

`mk-rootfs.sh` 每次构建都会**重写** `yocto/build/conf/local.conf`，直接改它会被覆盖。持久化配置写到 `yocto/build/conf/site.conf`（bitbake 自动包含，`build.sh` 不覆盖）。缓存保持 SDK 内置目录，不做重定向。

```conf
BB_NUMBER_THREADS = "2"
PARALLEL_MAKE = "-j 2"

# 空间紧张时再启用（会删除 recipe 的中间产物）
# INHERIT += "rm_work"

# weston 依赖 PAM（若使用图形镜像）
DISTRO_FEATURES:append = " pam"
```

> MACHINE 已确认：`yocto/meta-rockchip/conf/machine/rockchip-rk3576-evb.conf`，设备树 `rockchip/rk3576-evb1-v10-linux.dtb`，U-Boot `rk3576_defconfig`。

#### 验收

```bash
bitbake -e | grep '^MACHINE='
bitbake core-image-minimal -n     # 解析通过，不实际编译
```

#### P3 实测记录（2026-11-07）

1. **lunch 非交互执行**：无 TTY 时 `./build.sh lunch <defconfig>` 仍会进菜单，改用等价写法：

```bash
./build.sh rockchip_rk3576_ido_evb7608_v1_hdmi_defconfig
# 输出 Switching to defconfig: .../device/rockchip/.chip/rockchip_rk3576_ido_evb7608_v1_hdmi_defconfig
```

2. **menuconfig 的等价操作**（TUI 不可用）：直接改 `output/.config` 后 `./build.sh olddefconfig`：

```bash
sed -i 's/^RK_ROOTFS_SYSTEM="buildroot"/RK_ROOTFS_SYSTEM="yocto"/;
        s/^RK_ROOTFS_SYSTEM_BUILDROOT=y/# RK_ROOTFS_SYSTEM_BUILDROOT is not set/;
        s/^# RK_ROOTFS_SYSTEM_YOCTO is not set/RK_ROOTFS_SYSTEM_YOCTO=y/' output/.config
./build.sh olddefconfig
```

3. **必须预处理的两项**：

```bash
git config --global gc.autoDetach false    # check-yocto 强制校验，否则直接退出
# RK_NETWORK_CHECK=y 会校验 www.google.com，不通即中止；改为 "# RK_NETWORK_CHECK is not set"
```

4. **嵌套 git 仓库**：SDK 的 `rksdk/*.conf` 用 `git://${TOPDIR}/../../<dir>` + `${AUTOREV}` 取本地源码，而离线包内**没有**任何嵌套 `.git`。已为下列目录建立本地仓库（`git init -b main && git add -A && git commit`），HEAD 即基线：

```
kernel-6.1  rkbin  tools  external/{rkwifibt,gstreamer-rockchip,mpp,alsa-config,
camera_engine_rkaiq,libmali,linux-rga}
```

> 缺失时典型报错：`git ls-remote file:///.../kernel => does not appear to be a git repository`，bitbake 在 `linux-libc-headers` 处 `Parsing halted due to errors`。

5. **解析结果**：`Parsing recipes...done.`，层列表含 meta、meta-poky、meta-yocto-bsp、meta-rockchip，`MACHINE = rockchip-rk3576-evb` 生效。

6. **当前阻塞：uninative**。构建启动后停在：

```
NOTE: Fetching uninative binary shim http://downloads.yoctoproject.org/releases/uninative/4.5/x86_64-nativesdk-libc-4.5.tar.xz
```

网络实测：`git.yoctoproject.org` / `git.openembedded.org` / `git.kernel.org` / `sourceware.org` / `pypi.org` / GitHub 均可达；**`downloads.yoctoproject.org`、`downloads.openembedded.org` 不可达**，国内 TUNA/USTC/阿里云均无 yocto releases 镜像。

两条可行路径：

| 路径 | 做法 | 代价 |
|---|---|---|
| 禁用 uninative（已采用） | 新建 `yocto/build/conf/site.conf`，写入 `INHERIT:remove = "uninative"` | 直接使用宿主 glibc 2.35，满足 scarthgap 要求；`site.conf` 会被 bitbake 自动包含，且 `build.sh` 不会覆盖 |
| 宿主代理 | Windows 代理开「允许局域网」，SDK 内 `export http_proxy/https_proxy` | 最稳，覆盖所有下载 |

> 采用禁用方案后可验证：`bitbake -e core-image-minimal | grep '^INHERIT='`，输出中不应再出现 `uninative`。
>
> 另：上一次被 `SIGTERM` 中断的构建可能残留 bitbake 服务，导致下一次报 `Unable to connect to bitbake server`。清掉 `yocto/build/tmp/bitbake.lock`、`bitbake.sock` 后重试即可，无需删 `tmp/cache`。

---

### P4 首次全量编译

实际入口（SDK 会自动生成 `local.conf`、调用 bitbake、最后打包 `output/firmware`）：

```bash
cd ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
env -u LD_LIBRARY_PATH nohup ./build.sh yocto > ~/yocto-rk3576/build.log 2>&1 &
tail -f ~/yocto-rk3576/build.log
```

日志固定写在 `~/yocto-rk3576/build.log`（不要用 `/tmp`，重启后会丢）。构建中断后重跑同一命令即可，已完成的 recipe 会命中 sstate，不会从零开始。

需要单步定位时，再按依赖顺序分别执行：

```bash
bitbake virtual/bootloader      # U-Boot
bitbake virtual/kernel          # 内核 + 设备树
bitbake core-image-minimal      # 最小根文件系统
```

最小镜像跑通后，再编完整镜像（weston / sato 或 SDK 默认镜像）。首次构建耗时较长，建议先完成 P0 扩容并给虚拟机打一个 VMware 快照（注意快照会占用磁盘）。

失败排查固定动作：

```bash
tail -n 100 yocto/build/tmp/work/<arch>/<recipe>/*/temp/log.do_<task>.*
free -h && df -h /
```

常见问题：
- `weston do_configure` 失败 → 缺 PAM，安装 `libpam0g-dev` 并加 `DISTRO_FEATURES:append = " pam"`，随后 `bitbake -c cleansstate weston`；
- OOM → 降低 `BB_NUMBER_THREADS` 与 `PARALLEL_MAKE`，确认 swap 已扩到 8GB；
- 空间不足 → 确认 tmp 在 ext4，考虑 `INHERIT += "rm_work"`。

#### 验收

`yocto/build/tmp/deploy/images/<machine>/` 下应出现：

- `*.rootfs.update.img`（SD 卡 / 整包烧录）
- `*.wic`
- `boot.img`、`uboot.img`、`rootfs.img`

---

### P5 烧录与板端验证

> 完整烧录步骤（RKDevTool / upgrade_tool / rkdeveloptool / SD 卡、分区表、串口验证、故障排查）见独立文档：[GUIDE04-RK3576-镜像烧录指南](GUIDE04-RK3576-镜像烧录指南.md)

#### 方式一：SD 卡（虚拟机内直接写）

把 USB 读卡器直通给虚拟机（VMware「虚拟机 → 可移动设备」中连接），确认设备名：

```bash
lsblk -o NAME,SIZE,MODEL
# 确认 /dev/sdX 是读卡器，切勿写错盘
sudo dd if=*.wic of=/dev/sdX bs=4M status=progress conv=fsync
sync
```

#### 方式二：Windows 侧 RKDevTool

1. 把 `update.img` 从虚拟机拷出（`scp`、U 盘，或在 VMware 设置中临时启用共享文件夹）；
2. Windows 安装 DriverAssistant，连接板卡 USB OTG；
3. 板卡进入 Loader / Maskrom 模式；
4. RKDevTool 选择 `update.img`，执行「升级固件」。

#### 串口

USB 转串口设备直通到虚拟机，使用 `minicom -D /dev/ttyUSB0 -b 1500000` 或 `picocom -b 1500000 /dev/ttyUSB0`；也可继续用 Windows 侧 MobaXterm。参数 1500000 8N1，无流控。

无串口工具时先安装：

```bash
sudo apt install -y minicom picocom
```

#### 验收

- 串口依次出现 U-Boot、kernel、systemd 日志并停在登录提示；
- `uname -a` 显示 6.1.x Rockchip 内核；
- `cat /proc/device-tree/model` 与板型一致；
- `dmesg | grep -iE "error|fail"` 无致命项。

---

### P6 归档与增量迭代

```bash
SDK=~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
ART=~/yocto-rk3576/artifacts/$(date +%F)
cd $SDK

mkdir -p $ART
cp yocto/build/conf/local.conf yocto/build/conf/bblayers.conf yocto/build/conf/site.conf $ART/
cp -a output/firmware/. $ART/
sha256sum $ART/update.img > $ART/update.img.sha256

# SDK 基线版本（本地 git 单提交）
git log --oneline -1 > $ART/sdk-baseline.txt
```

- 需要给同事或宿主机留档时，再用 `scp` / U 盘拷出 `~/yocto-rk3576/artifacts`；
- 日常迭代只编目标 recipe，例如 `bitbake linux-rockchip -c compile -f`；
- 需要回收虚拟机磁盘空间时：`wsl`/VHD 相关操作已不适用，改为宿主机上对 VMware 虚拟磁盘执行「压缩」（`vmware-vdiskmanager -k` 或图形界面「虚拟机设置 → 磁盘 → 压缩」），执行前关闭虚拟机并在客户机内清理无用文件。

---

## 5. 资源预算

| 项 | 预估占用 | 说明 |
|---|---|---|
| 源码 | 43GB | 离线包解压，含 16GB `.git` |
| build/tmp | 60–120GB | 与镜像类型强相关 |
| 下载缓存 `yocto/packages` | 20–40GB | 可跨工程复用 |
| sstate-cache | 20–50GB | 大幅加速二次编译 |
| **合计** | **150–250GB** | 根分区可用 444GB，可覆盖；建议保持 ≥100GB 余量 |

内存基线：当前 7.7GB 内存 + 扩容后 8GB swap，并行度 `-j2`；建议提到 12GB 内存、6–8 vCPU 后使用 `-j4`~`-j6`。如需编译 chromium/Qt 等重型组件，需提升宿主机物理内存或改用独立编译服务器。

---

## 6. 风险与对策

| 风险 | 后果 | 对策 |
|---|---|---|
| 仅 2 vCPU | 编译极慢、并行度低 | 已按 2 vCPU 定档，锁 `-j2`，首次构建安排在空闲时段；后续可随时扩容提速 |
| 内存 7.7GB 触发 OOM | bitbake 被 OOM Killer 终止 | swap 扩到 8GB + `-j2` + 先编最小镜像 |
| 离线包解压不完整 | 目录缺失，构建报缺文件 | `git status --porcelain` 检查后 `git checkout -- .` 恢复 |
| 误删源码文件 | 同上 | 本地 `.git` 可还原；保留原始 tar.gz（16.9GB）作双保险 |
| MACHINE / defconfig 选错 | bitbake 或打包失败 | 以 `build.sh lunch` 与 `conf/machine` 为准 |
| pseudo / xattr 异常 | rootfs 生成阶段失败 | 确认全程在 ext4（`/dev/sda3`），不跨 `/mnt/*` |
| 磁盘被中间产物吃满 | 编译中断且清理麻烦 | 定期 `df -h /`，必要时 `INHERIT += "rm_work"` |
| VMware 快照堆积 | 虚拟机磁盘暴涨、性能下降 | 快照只用于关键节点，用完及时删除 |
| USB 直通失效 | 无法烧录或看不到串口 | 确认 USB 控制器已启用，在「可移动设备」中手动连接 |
| 虚拟机异常断电 | 源码/构建产物损坏 | 每阶段结束归档 manifest 与镜像，关键节点打快照 |

---

## 7. 里程碑验收

| 里程碑 | 判定标准 |
|---|---|
| M0 环境就绪 | 根分区可用 ≥400GB；swap ≥8GB；依赖全部安装 |
| M1 源码就绪 | 离线包解压完整；`git status` 零变更；体积在预期区间 |
| M2 镜像产出 | `output/firmware/update.img` 生成且分区校验通过 |
| M3 板端启动 | 烧录后串口登录成功，内核与设备树信息正确 |
| M4 可迭代 | 新增自定义 layer / 修改设备树后可增量编译并复现镜像 |

---

## 8. 常用命令速查

```bash
SDK=~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5

# 进入构建环境
cd $SDK/yocto && source oe-init-build-env build

# 查看可用 MACHINE
ls $SDK/yocto/meta-rockchip/conf/machine/*rk3576*.conf

# 单 recipe 增量编译
bitbake -c compile -f <recipe>
bitbake <recipe> -c cleansstate

# 查看 recipe 变量
bitbake -e <recipe> | grep ^VAR

# 磁盘与内存
df -h /
free -h
du -sh yocto/build/tmp yocto/packages yocto/build/sstate-cache

# 源码版本
cd $SDK && git log --oneline -1 && git status --porcelain | wc -l

# 串口
minicom -D /dev/ttyUSB0 -b 115200

# 烧录 SD 卡（先 lsblk 确认设备）
lsblk -o NAME,SIZE,MODEL
sudo dd if=*.wic of=/dev/sdX bs=4M status=progress conv=fsync && sync
```

---

## 9. 参考链接

- [Radxa Yocto Build System（Rockchip SDK Yocto 用法参考）](https://docs.radxa.com/en/rock4/rock4d/other-os/yocto/build-system)
- [Firefly ROC-RK3576-PC 编译说明](https://community.t-firefly.com/en/docs/products/motherboard/ROC-RK3576-PC/linux-compile)
- [Yocto Project System Requirements](https://docs.yoctoproject.org/4.0.33/ref-manual/system-requirements.html)
- [Yocto Project Quick Build](https://docs.yoctoproject.org/4.0.11/brief-yoctoprojectqs/index.html)
- [Rockchip Linux SDK manifests](https://github.com/rockchip-linux/manifests)
- [清华 TUNA git-repo 镜像](https://mirrors.tuna.tsinghua.edu.cn/git/git-repo)

---

## 10. 待确认事项

| 编号 | 事项 | 影响 |
|---|---|---|
| 1 | ~~SDK 具体发布版本与 manifest 文件名~~ | 已定：`rk3576_linux6.1.99_release-rkr5` 离线包 |
| 2 | ~~EVB 具体型号与 MACHINE 名~~ | 已定：IDO-EVB7608 / `rockchip-rk3576-evb` |
| 3 | 目标镜像类型（minimal / weston / 厂商默认） | 决定磁盘与内存预算 |
| 4 | ~~SDK 离线包路径~~ | 已定：`~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5` |
| 5 | ~~是否扩容 vCPU / 内存~~ | 已定：不扩容，按 2 vCPU 推进，`-j2` |
