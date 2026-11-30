# RK3576 Android 开发环境搭建指南

| 项目 | 内容 |
|---|---|
| 目标芯片 | Rockchip RK3576（IDO-EVB7608 评估板） |
| 编译宿主 | **外部 x86_64 机器**（物理机 / 云主机），Ubuntu 22.04 LTS |
| 烧录宿主 | 当前 VMware 虚拟机（Ubuntu 22.04.5），仅烧录与板端验证 |
| 编译工作区 | `/home/<user>/rk3576_android14`（ext4，独立 SSD） |
| 现有 SDK | `rk3576_linux6.1.99_release-rkr5`（**Linux/Yocto，不含 Android 源码**） |
| 文档版本 | v1.0 |
| 更新日期 | 2026-11-12 |

> 说明：现有 SDK `src/` 下只有 `app / device / external / kernel-6.1 / u-boot`，没有 AOSP 的 `build / frameworks / system / vendor`，也不存在 `build.sh android`。Android 必须使用独立的 Rockchip Android SDK，**不能**从现有 Linux SDK 就地编出。
>
> 分工原则：编译机只产出 `update.img`，本机只负责烧录与验证，两侧通过 `scp` 传递单个文件。

---

## 1. 目标与范围

在外部编译机上搭建 RK3576 Android 编译环境，完成以下闭环：

1. 获取与板卡匹配的 Rockchip Android 14/15 SDK；
2. 配置出可烧录的整包镜像 `update.img`；
3. 将产物取回本机，整包烧录到 IDO-EVB7608；
4. 通过串口 + adb 验证启动，并支持回滚到原 Linux 固件。

不在本阶段范围：量产签名与 AVB 定制、OTA 服务、GMS 认证、Android 应用开发（Android Studio 侧另行配置）。

---

## 2. 为什么不在当前虚拟机编译

| 资源 | 当前虚拟机 | Android 14 需求 | 结论 |
|---|---|---|---|
| CPU | 2 vCPU | ≥ 8 核，建议 16 核 | 不足 |
| 内存 | 7.7 GB | ≥ 16 GB，建议 32 GB | 不足（soong 峰值易 OOM） |
| 磁盘 | 388 GB 可用 | 500 GB（源码 + out + ccache） | 勉强，无余量 |
| 网络 | 限制访问境外站点 | 需访问 Rockchip GitLab / 厂商网盘 | 有风险 |

结论：本机仅承担烧录、串口调试与镜像归档；编译在外部机器完成。

---

## 3. 编译机规格与目录规划

### 3.1 规格

| 项目 | 最低 | 建议 |
|---|---|---|
| CPU | 8 核 | 16 核及以上 |
| 内存 | 16 GB | 32 GB |
| 磁盘 | 300 GB | 500 GB 独立 SSD |
| 文件系统 | ext4 | ext4（**禁止** NTFS / exFAT / SMB 共享目录） |
| 系统 | Ubuntu 20.04 x86_64 | Ubuntu 22.04 x86_64 |

### 3.2 目录规划

```text
/home/<user>/
├── rk3576_android14/          # SDK 源码（repo 工作区）
│   ├── device/rockchip/rk3576/
│   ├── kernel-6.1/
│   ├── u-boot/
│   ├── build/ frameworks/ system/ vendor/
│   └── rockdev/Image-<board>/  # 产物：update.img、MiniLoaderAll.bin
└── .ccache/                   # 编译缓存，独立 50 GB
```

产物不要放在 SDK 目录内的其他位置，Rockchip 的 `build.sh` 与 `mkimage` 默认读写 `rockdev/`。

---

## 4. 阶段计划

| 阶段 | 内容 | 状态 |
|---|---|---|
| P0 | 编译机准备与依赖安装 | 待开始 |
| P1 | 获取 Android SDK | 待开始 |
| P2 | 选板与 defconfig 确认 | 待开始 |
| P3 | 首次全量编译 | 待开始 |
| P4 | 产物取回与整包烧录 | 待开始 |
| P5 | 板端验证与回滚预案 | 待开始 |

### P0 编译机准备

```bash
sudo apt update && sudo apt install -y \
  git repo curl python3 rsync flex bison build-essential \
  zip unzip libncurses5 libncurses5-dev libssl-dev liblz4-tool \
  gcc-multilib g++-multilib device-tree-compiler ccache
```

JDK 以 SDK 自带 `prebuilts/jdk/` 为准（Android 14 官方要求 JDK 17），一般无需系统安装；如缺，再 `apt install openjdk-17-jdk`。

配置 ccache（重复编译提速，必配）：

```bash
cat >> ~/.bashrc <<'EOF'
export USE_CCACHE=1
export CCACHE_DIR=$HOME/.ccache
export CCACHE_MAXSIZE=50G
export CCACHE_EXEC=/usr/bin/ccache
EOF
source ~/.bashrc
ccache -s
```

> 内存 16 GB 的机器务必同时配置 16–32 GB swap，否则 `-j` 并发下极易被 OOM killer 中断。

### P1 获取 Android SDK

**首选：向触觉智能索取 EVB7608 的 Android SDK 压缩包。** 包内应包含 `device/rockchip/rk3576/` 下与 `ido-evb7608` 对应的 defconfig、底板 DTS、屏参与 WiFi/BT 模组适配，可省掉整块 DTS 移植工作。

**备选：Rockchip 公版 repo 同步**

```bash
mkdir -p ~/rk3576_android14 && cd ~/rk3576_android14
repo init --repo-url=https://gitlab.com/rockchip-linux/repo \
          -u https://gitlab.com/rockchip-linux/manifests \
          -b <RK3576 Android 14 对应分支> \
          -m <对应 manifest xml>
repo sync -c -j8 --no-tags --no-clobber
```

manifest 的分支名与 xml 文件名随 release 变化，以厂商/Rockchip 发布说明为准，不要凭经验硬写。

完整性检查：

```bash
ls device/rockchip/rk3576/ | grep -i evb7608
ls build/envsetup.sh kernel-6.1 u-boot prebuilts/jdk
```

### P2 选板与 defconfig

```bash
cd ~/rk3576_android14
./build.sh lunch          # 交互选择板卡与屏参
# 或直接指定，例如 HDMI 版本：
./build.sh rockchip_rk3576_ido_evb7608_v1_hdmi_defconfig
```

屏参必须与底板实际接口一致（HDMI / EDP / LVDS / MIPI 四选一）。选错的表现是串口启动正常但屏幕黑屏。

### P3 首次全量编译

```bash
time ./build.sh -UKAup -J$(nproc)
```

参数含义以 `./build.sh -h` 输出为准（通常 `-U` u-boot、`-K` kernel、`-A` android、`-u` update.img 打包）。产物：

```bash
ls -lh rockdev/Image-<board>/
# update.img            整包固件，用于烧录
# MiniLoaderAll.bin     一级 loader，救砖/分区烧写用
# parameter.txt         Android GPT 分区表
# boot.img dtbo.img vbmeta.img super.img vendor_boot.img
```

### P4 产物取回与整包烧录

```bash
# 编译机
scp rockdev/Image-<board>/update.img jluo@<本机IP>:/home/jluo/yocto-rk3576/artifacts/

# 本机
cd ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
sudo ./rkbin/tools/upgrade_tool ld
sudo ./rkbin/tools/upgrade_tool ef          # 先擦除，清旧 GPT 与 misc 标志
sudo ./rkbin/tools/upgrade_tool uf ~/yocto-rk3576/artifacts/update.img
sudo ./rkbin/tools/upgrade_tool rd
```

烧录细节（进 Loader/Maskrom、VMware USB 直通、udev 规则）见 [GUIDE04-RK3576-镜像烧录指南](GUIDE04-RK3576-镜像烧录指南.md)。

> **只能整包升级。** Android 使用 GPT + 动态分区（`super` / `dtbo` / `vbmeta` / `vendor_boot`），与 Linux 的 `parameter.txt` 不是同一套，单分区写 `boot` 会直接起不来。

### P5 板端验证与回滚

串口参数 **1500000 8N1**，无流控：

```bash
sudo minicom -D /dev/ttyUSB0 -b 1500000
```

启动后验证：

```bash
getprop ro.build.version.release
getprop ro.build.type            # 期望 userdebug（可 root）
adb devices                      # USB 或 adb connect <ip>:5555
ls /dev/block/by-name/ | head
dmesg | grep -iE "mmc|sdhci" | head
```

回滚预案（刷回 Linux）：

```bash
sudo ./rkbin/tools/upgrade_tool ef
sudo ./rkbin/tools/upgrade_tool uf ~/yocto-rk3576/artifacts/<linux_update.img>
```

因此**烧 Android 前必须先把当前 Linux 的 `update.img` 与 `MiniLoaderAll.bin` 归档到 `artifacts/`**，否则回滚要重编 Yocto。

---

## 5. 资源预算

| 项 | 占用 |
|---|---|
| SDK 源码 | 约 180 GB |
| `out/` 编译中间产物 | 约 100–150 GB |
| `ccache` | 50 GB |
| 整包产物 `update.img` | 1–3 GB |
| 全量编译耗时（16 核 / 32 GB） | 约 2–4 小时；增量 10–30 分钟 |

---

## 6. 风险与对策

| 风险 / 现象 | 原因 | 对策 |
|---|---|---|
| `repo sync` 反复中断 | 网络不稳或境外源 | 加 `--no-clobber`、降 `-j4`；优先用厂商整包 |
| soong 编译被 OOM kill | 内存不足 | 加 16–32 GB swap，降 `-J6`；根本解是加内存 |
| `boot.img` 刷入后不启动 | 误用了 Linux SDK 的 `kernel-6.1` | Android 必须用 Android SDK 自带内核分支 |
| 串口正常但黑屏 | lunch 屏参 defconfig 选错 | 按实际接口重选 defconfig 重编 |
| 卡开机 logo 循环 | userdata / misc 残留 | `upgrade_tool ef` 后整包重刷 |
| 编译报 JDK 版本错误 | 系统 JDK 与 SDK 不匹配 | 使用 `prebuilts/jdk/`，或对齐 Android 14 的 JDK 17 |
| 磁盘写满 | out + ccache 超预算 | `ccache -C` 清理，或删除 `out/` 重编 |
| 只换 `boot.img` 后分区错乱 | Android 依赖 GPT 动态分区 | 一律整包升级 |

---

## 7. 常用命令速查

```bash
# 进入编译环境
cd ~/rk3576_android14 && source build/envsetup.sh

# 选择配置
./build.sh lunch

# 全量编译并打包
./build.sh -UKAup -J$(nproc)

# 只编 kernel
./build.sh -K -J$(nproc)

# 只打包 update.img
./build.sh -u

# 清理
./build.sh -c            # 清理 out
rm -rf out/ rockdev/     # 彻底重来（保留 ccache）

# 查看 ccache 命中率
ccache -s

# 产物
ls -lh rockdev/Image-<board>/update.img
```

---

## 8. 参考链接

- Rockchip Linux/Android SDK 发布说明：以厂商提供的 `Rockchip_RK3576_*_SDK_Release_*.pdf` 为准
- 烧录与分区说明：本工作区 [GUIDE04-RK3576-镜像烧录指南](GUIDE04-RK3576-镜像烧录指南.md)
- Linux/Yocto 侧环境：本工作区 [GUIDE01-RK3576-Yocto开发环境搭建指南](GUIDE01-RK3576-Yocto开发环境搭建指南.md)

---

## 9. 待确认事项

| 事项 | 状态 |
|---|---|
| 触觉智能是否提供 EVB7608 的 Android 14 SDK / 现成 `update.img` | 待确认 |
| 编译机具体配置与网络（能否直连 Rockchip GitLab） | 待确认 |
| 板卡实际显示接口（HDMI / EDP / LVDS / MIPI） | 待确认 |
| 是否需要量产签名与 AVB（影响后续 key 方案） | 待确认 |
