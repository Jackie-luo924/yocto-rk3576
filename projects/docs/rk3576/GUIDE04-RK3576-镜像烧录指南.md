# RK3576 镜像烧录指南

> 适用板卡：IDO-EVB7608（`rockchip-rk3576-evb`）
> SDK：`rk3576_linux6.1.99_release-rkr5`，Yocto（poky scarthgap）
> 文档版本：v1.0 ｜ 2026-11-07

---

## 0. 当前状态

根文件系统镜像尚未生成。`./build.sh yocto` 仍在运行（2 vCPU / `-j2`，共 6640 个任务），当前阶段是 native 依赖下载与编译，`output/firmware/` 为空。

构建完成后再按本文烧录。判断是否完成：

```bash
cd ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
ls -lh output/firmware/                              # 出现 update.img、boot.img 等
ls -lh yocto/build/tmp/deploy/images/rockchip-rk3576-evb/
grep -aE "Tasks Summary|ERROR" /tmp/p4_yocto.log | tail -5
```

若 `update.img` 缺失，检查 `output/.config` 中 `RK_UPDATE=y`，然后单独打包：

```bash
env -u LD_LIBRARY_PATH ./build.sh firmware
```

---

## 1. 产物清单

| 文件 | 路径 | 用途 |
|---|---|---|
| `update.img` | `output/firmware/update.img` | **整包固件**，一次写入全部分区（含 loader、parameter、uboot、boot、rootfs） |
| `MiniLoaderAll.bin` | `output/firmware/MiniLoaderAll.bin` | 一级 loader（DDR 初始化 + 引导），分区烧写/进入 Loader 模式时使用 |
| `parameter.txt` | `output/firmware/parameter.txt` | 分区表，定义各分区起始扇区与大小 |
| `uboot.img` | `output/firmware/uboot.img` | U-Boot 与 trust |
| `boot.img` | `output/firmware/boot.img` | 内核 + 设备树 + 资源 |
| `rootfs.img` | `output/firmware/rootfs.img` | 根文件系统（Yocto `rootfs.ext4` 的软链） |
| `Misc.img` | `output/firmware/Misc.img` | 启动模式标志（recovery/normal） |
| `rootfs.ext4` | `output/yocto/rootfs.ext4` | Yocto 原始根文件系统，调试时可直接挂载 |

---

## 2. 烧录前准备

**硬件**

- USB Type-C / OTG **数据线**（很多线只供电，必须确认可传数据）
- 12V 电源适配器
- 可选：USB 转 TTL 串口模块，用于看启动日志

**工具（SDK 内已自带）**

| 平台 | 工具 | 位置 |
|---|---|---|
| Windows | RKDevTool v3.36 | `tools/windows/RKDevTool/RKDevTool_Release/` |
| Windows | 驱动 DriverAssitant v5.13 | `tools/windows/DriverAssitant_v5.13.zip` |
| Linux | `upgrade_tool`（静态编译） | `rkbin/tools/upgrade_tool` |
| Linux | `rkdeveloptool` | `rkbin/tools/rkdeveloptool` |

**Linux 权限（虚拟机内）**

```bash
echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="2207", MODE="0666", GROUP="plugdev"' \
  | sudo tee /etc/udev/rules.d/99-rockchip.rules
sudo udevadm control --reload-rules && sudo udevadm trigger
sudo usermod -aG plugdev $USER      # 重新登录生效
```

**VMware USB 直通**

虚拟机 → 可移动设备 → 找到 `Rockusb Device` 或 `RK3576` → 连接到虚拟机。宿主机 Windows 上就不能再用 RKDevTool 了，两者只能二选一。

---

## 3. 进入烧录模式

| 模式 | 进入方式 | 识别特征 |
|---|---|---|
| Loader | 系统内执行 `reboot loader`；或按住 RECOVERY 键上电 | `lsusb` 出现 `2207:350a` 等，RKDevTool 显示「发现一个 LOADER 设备」 |
| Maskrom | 按住 MASKROM 键上电；或按底板丝印短接（不同底板位置不同） | `2207:350b` 等，RKDevTool 显示「发现一个 MASKROM 设备」 |

按键名称与短接点以 IDO-EVB7608 底板丝印和厂商说明为准，不要凭经验乱短接。

确认设备：

```bash
lsusb | grep -i 2207
sudo ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5/rkbin/tools/rkdeveloptool ld
```

---

## 4. 方式 A：Windows RKDevTool（推荐，最省事）

1. 解压 `DriverAssitant_v5.13.zip`，运行 `DriverInstall.exe`，安装 Rockchip 驱动（装完重启一次更稳）。
2. 打开 `RKDevTool_Release/RKDevTool.exe`，确认底部状态为「发现一个 LOADER 设备」或「MASKROM 设备」。
3. 切到 **升级固件** 页 → 点「固件」选择 `output/firmware/update.img`（把该文件从虚拟机复制到 Windows 本地，不要指网络盘）。
4. 点 **升级**，等待进度 100% 与「升级完成」，设备自动重启。

> 整包升级会自动处理 loader 和分区表，不需要手动填地址。只有做单分区替换时才用「下载镜像」页，且地址必须按 `parameter.txt` 换算（见第 7 节）。

---

## 5. 方式 B：Linux `upgrade_tool`（虚拟机内）

```bash
cd ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
TOOL=$PWD/rkbin/tools/upgrade_tool

sudo $TOOL ld                       # 列出设备，确认已识别
sudo $TOOL uf output/firmware/update.img    # 整包升级
sudo $TOOL rd                       # 复位重启
```

常用子命令：

| 命令 | 含义 |
|---|---|
| `ld` | 列出已连接设备 |
| `uf <update.img>` | 升级整包固件 |
| `db <MiniLoaderAll.bin>` | 下载 loader（分区烧写前必须先做） |
| `pl` | 打印分区表 |
| `rd` | 复位设备 |
| `ef loader\|firmware` | 擦除 |

只更新某一分区（先 `db` 再写）：

```bash
sudo $TOOL db output/firmware/MiniLoaderAll.bin
sudo $TOOL di -b output/firmware/boot.img    # 写 boot 分区
sudo $TOOL rd
```

`di` 的 `-b/-k/-s/-r/-m/-u` 分别对应 boot/kernel/system/recovery/misc/userdata 语义，具体以 `upgrade_tool -h` 输出为准。

---

## 6. 方式 C：`rkdeveloptool`（开源，扇区地址直观）

```bash
cd ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
TOOL=$PWD/rkbin/tools/rkdeveloptool

sudo $TOOL ld                                   # 列设备
sudo $TOOL db output/firmware/MiniLoaderAll.bin # 下载 loader
sudo $TOOL wl 0x0 output/firmware/update.img    # 从 0 扇区写整包
sudo $TOOL rd
```

单分区写入时直接用 `parameter.txt` 里的起始扇区，例如 boot：

```bash
sudo $TOOL wl 0x8000 output/firmware/boot.img   # 0x8000 = 16MiB 处
```

按分区名写入（需要已写 GPT）：

```bash
sudo $TOOL gpt output/firmware/parameter.txt
sudo $TOOL wlx boot output/firmware/boot.img
```

---

## 7. 分区表（`parameter.txt`）

| 分区 | 起始扇区 | 起始偏移 | 大小 |
|---|---|---|---|
| uboot | 0x00004000 | 8 MiB | 4 MiB |
| misc | 0x00006000 | 12 MiB | 4 MiB |
| boot | 0x00008000 | 16 MiB | 64 MiB |
| recovery | 0x00028000 | 80 MiB | 128 MiB |
| backup | 0x00068000 | 208 MiB | 32 MiB |
| userdata | 0x00078000 | 240 MiB | 2 GiB |
| oem | 0x00478000 | 2288 MiB | 128 MiB |
| rootfs | 0x004B8000 | 2416 MiB | 剩余全部（grow） |

换算关系：偏移字节 = 起始扇区 × 512。烧录单分区时，起始地址一律以构建产物里的 `output/firmware/parameter.txt` 为准，不要用本文表格代替。

---

## 8. 方式 D：SD 卡

本 SDK 默认产出 eMMC 固件。若要 SD 卡启动，先在 `menuconfig` 里把 Update → storage 改成 `sdcard`（`RK_UPDATE_STORAGE_SDCARD=y`），重新构建后再用上面任一方式烧到 SD 卡。

如果拿到的是完整块设备镜像（`.wic` 等），可直接 dd：

```bash
lsblk                                     # 确认 SD 卡设备名，例如 /dev/sdb
sudo dd if=<image> of=/dev/sdb bs=4M conv=fsync status=progress
sync
```

**务必确认 `of=` 是 SD 卡而不是系统盘**，写错会直接毁掉虚拟机。

---

## 9. 首次启动验证

串口参数：**1500000 8N1**，无流控（RK3576 调试串口只支持 115200 / 1500000，SDK 默认 1500000）。

```bash
sudo minicom -D /dev/ttyUSB0 -b 1500000     # 或 picocom -b 1500000 /dev/ttyUSB0
```

启动后检查：

```bash
cat /proc/cmdline
lsblk
dmesg | grep -iE "mmc|dwmmc|sdhci" | head
cat /etc/os-release
```

HDMI 接显示器应能看到内核 logo 与 weston 桌面（若构建的是图形镜像）。

---

## 10. 常见问题

| 现象 | 原因 | 处理 |
|---|---|---|
| RKDevTool 一直「没有发现设备」 | 驱动未装、线是充电线、没进 Loader/Maskrom | 重装 DriverAssitant；换数据线；按住 RECOVERY 上电 |
| Linux 下 `ld` 报 `No device` | 权限或 USB 未直通 | 配 udev 规则、`sudo`、VMware 里连接 Rockusb 设备 |
| 烧录中途 USB 断开 | VMware 抢占设备、线材接触不良 | 关闭宿主机对设备的占用，换线/换口 |
| 找不到 `update.img` | `RK_UPDATE` 未开启或构建未到打包阶段 | 确认 `output/.config` 中 `RK_UPDATE=y`，再 `./build.sh firmware` |
| 报 `size exceed parameter's ... partition size limit` | 镜像超过 `parameter.txt` 分区上限 | 改 `parameter.txt` 扩大对应分区，或精简镜像 |
| 烧录成功但不启动 | 存储介质不对（eMMC/SD/SPI）、分区表不匹配 | 看串口日志定位停在哪一级（loader / uboot / kernel） |
| 串口无输出 | 波特率不对、TX/RX 接反、没共地 | 改 1500000，交换 TX/RX，接 GND |
| 需要备份原机固件 | 防刷坏 | `sudo rkdeveloptool rfi` 看容量后 `rl 0x0 <扇区数> backup.bin` |

---

## 11. 一句话流程

```bash
# 1) 构建完成，确认产物
cd ~/yocto-rk3576/rk3576_linux6.1.99_release-rkr5
ls -lh output/firmware/update.img

# 2) 板子进 Loader/Maskrom，VMware 直通 Rockusb 设备
lsusb | grep -i 2207

# 3) 整包烧录
sudo ./rkbin/tools/upgrade_tool uf output/firmware/update.img
sudo ./rkbin/tools/upgrade_tool rd

# 4) 串口 1500000 看启动日志
```
