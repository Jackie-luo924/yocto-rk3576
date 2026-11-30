# RK3576 Android 镜像烧录指南

> 适用板卡：IDO-EVB7608-V1B（`rk3576_u`）
> 系统：Android 14（内核 Linux 6.1.75）｜ 存储：eMMC5.1（32/64/128/256GB）
> SDK：`rk3576_android14_v1.0` ｜ 文档版本：v1.0 ｜ 2026-11-16

---

## 0. 本文与 GUIDE04 的区别

| | [GUIDE04（Linux/Yocto）](GUIDE04-RK3576-镜像烧录指南.md) | **本文（Android 14）** |
|---|---|---|
| SDK | `rk3576_linux6.1.99_release-rkr5` | `rk3576_android14_v1.0` |
| 分区表 | `parameter.txt`（传统固定分区） | **GPT 动态分区**（`super.img` 含 system/vendor/product/odm） |
| 固件产物 | `output/firmware/update.img` | `rockdev/Image-rk3576_u/` 下的整包镜像 |
| 进 Loader | `reboot loader` / RECOVERY 键上电 | `adb reboot loader` / REC 键上电 |

烧录工具（RKDevTool / upgrade_tool）与进入 Maskrom/Loader 的硬件操作**两侧一致**，差异只在「固件从哪来、分区怎么分」。

---

## 1. 烧录前准备

### 1.1 固件产物（来自 Android SDK 编译）

源码与编译环境见 [GUIDE02-RK3576-Android开发环境搭建指南](GUIDE02-RK3576-Android开发环境搭建指南.md) 与
[GUIDE03-RK3576-Android14-Docker编译指南](GUIDE03-RK3576-Android14-Docker编译指南.md)。一键编译与打包：

```bash
cd rk3576_android14_v1.0/
source build/envsetup.sh
lunch rk3576_u-userdebug
./build.sh -UKAu        # 一键：U(uboot) K(kernel) A(android) u(打包整包固件)
```

打包完成后整包固件在：

```text
rockdev/Image-rk3576_u/IDO_EVB7608_V1B_Android14_HDMI4K_DP4K_20241126-XXXX.img
```

该目录同时包含分区镜像（GPT 布局），单分区烧写时用得到：

| 文件 | 作用 |
|---|---|
| `MiniLoaderAll.bin` | 一级 loader（DDR 初始化 + 引导），分区烧写前必须先下载 |
| `parameter.txt` | 生成 GPT 分区表的参数（Android 用 GPT 动态分区） |
| `uboot.img` / `misc.img` | U-Boot 与 trust / 启动模式标志 |
| `boot.img` | 内核 + 设备树 + 资源（resource） |
| `recovery.img` | Recovery 分区 |
| `dtbo.img` / `vbmeta.img` | DTBO / AVB 校验 |
| `super.img` | **动态分区镜像**，内部包含 system / vendor / product / odm |

> 若走厂商预编译固件，直接拿到上面的整包 `.img` 即可，跳过编译。

### 1.2 硬件

- **USB Type-C 数据线**（必须是数据线，不是纯充电线）——接板子 **J8**（USB3.2 Gen1 OTG + DP1.4），这是烧录口。
- 12V 电源适配器（板子供电 DC 12V@2A）。
- 可选：USB 转 TTL（CH340），接调试串口 **J6**，用来看启动日志。

### 1.3 工具与驱动

| 平台 | 工具 | 说明 |
|---|---|---|
| Windows | RKDevTool + DriverAssitant | SDK `tools/windows/` 内；或 Rockchip 官方下载 |
| Linux | `upgrade_tool`（静态编译） | SDK `rkbin/tools/upgrade_tool` |

Linux 下权限（udev）：

```bash
echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="2207", MODE="0666", GROUP="plugdev"' \
  | sudo tee /etc/udev/rules.d/99-rockchip.rules
sudo udevadm control --reload-rules && sudo udevadm trigger
sudo usermod -aG plugdev $USER      # 重新登录生效
```

---

## 2. 进入烧录模式

| 模式 | 进入方式 | 识别特征 |
|---|---|---|
| **Loader** | 系统内执行 `adb reboot loader`；或断电后按住 **REC 键**再上电 | RKDevTool 显示「发现一个 LOADER 设备」；`lsusb` 出现 `2207:350a` |
| **Maskrom** | 板子断电后按住 **REC 键**（或按底板丝印短接 eMMC 的 CLK）再上电 | RKDevTool 显示「发现一个 MASKROM 设备」；`lsusb` 出现 `2207:350b` |

> **REC 键位置**：板上丝印 **`SW3 Recovery Key`**，白色圆形贴片轻触键，位于主板顶边右侧、`J8 Type-C（USB OTG）` 右边约 2 cm，夹在 `J24 HDMI-RX` 与 `LED1 / J37 耳机座` 之间（见《IDO-EVB7608-V1 Linux使用手册》§1.1 主板照片）。按键很小，需用指甲按住。不要凭经验短接其他测试点。

确认设备：

```bash
lsusb | grep -i 2207
sudo ./rkbin/tools/upgrade_tool ld       # 列出已连接设备
```

---

## 3. 方式 A：Windows RKDevTool 整包烧录（推荐）

1. 解压并运行 `DriverAssitant` 的 `DriverInstall.exe` 安装 Rockchip 驱动（装完重启一次更稳）。
2. 打开 `RKDevTool.exe`，确认底部状态为「发现一个 LOADER 设备」或「MASKROM 设备」。
3. 切到 **升级固件** 页 → 点「固件」选择 `rockdev/Image-rk3576_u/` 下的整包 `.img`（复制到 Windows 本地，不要指网络盘）。
4. 点 **升级**，等进度 100% 与「升级完成」，设备自动重启进入 Android。

> 整包升级自动处理 loader 和 GPT 分区表，不需要手动填地址。只有做单分区替换时才用「下载镜像」页（见第 5 节）。

---

## 4. 方式 B：Linux `upgrade_tool` 整包烧录

```bash
cd rk3576_android14_v1.0/
TOOL=$PWD/rkbin/tools/upgrade_tool

sudo $TOOL ld                                    # 列出设备，确认已识别
sudo $TOOL uf rockdev/Image-rk3576_u/update.img  # 整包升级（update.img 或厂商命名的整包 .img）
sudo $TOOL rd                                    # 复位重启
```

### 4.1 一键烧录脚本（推荐）

Android SDK 根目录提供 [flash-android.sh](../../Android14/flash-android.sh)，封装了
「MD5 校验 → `ld` 设备检查 → 可选 `ef` 擦除 → `uf` 整包烧录 → `rd` 复位」：

```bash
cd /home/jluo/yocto-rk3576/Android14
./flash-android.sh                    # 自动选 rockdev/Image-rk3576_u 下最新的整包镜像
./flash-android.sh -e                 # 先擦除再烧录（GPT/misc 残留导致起不来时）
./flash-android.sh -y                 # 跳过交互确认
./flash-android.sh -i rockdev/Image-rk3576_u/IDO_EVB7608_V1B_Android14_HDMI4K_DP4K_20261116-0149.img
```

脚本会自动 `sudo` 提权，并在找不到设备时提示检查 Loader/MaskROM 模式与 USB 直通。

> Linux SDK 根目录的 `rkflash.sh` 不能用于 Android：它按 Linux 平铺分区（`rootfs.img`/`trust.img`）逐分区 `di` 烧写，
> 而 Android 使用 GPT 动态分区（`super.img`/`dtbo.img`/`vbmeta.img`），必须走整包 `uf`。

常用子命令：

| 命令 | 含义 |
|---|---|
| `ld` | 列出已连接设备 |
| `uf <update.img>` | 升级整包固件 |
| `db <MiniLoaderAll.bin>` | 下载 loader（分区烧写前必须先做） |
| `pl` | 打印分区表（Android 显示 GPT 分区） |
| `rd` | 复位设备 |
| `ef loader\|firmware` | 擦除 |

---

## 5. 分区烧写（Android GPT 动态分区）

Android 用 **GPT 动态分区**，`super.img` 内嵌 system/vendor/product/odm。整包升级通常够用；仅替换单分区时用「下载镜像」页（RKDevTool）或 `upgrade_tool`，地址由 `rockdev/Image-rk3576_u/parameter.txt` 决定。

RKDevTool「下载镜像」页填法示例（勾选后按 `parameter.txt` 对齐）：

| 分区 | 镜像 |
|---|---|
| uboot | `uboot.img` |
| misc | `misc.img` |
| boot | `boot.img` |
| recovery | `recovery.img` |
| dtbo | `dtbo.img` |
| vbmeta | `vbmeta.img` |
| super | `super.img`（system+vendor+product+odm 合并） |

`upgrade_tool` 分区写示例（先 `db` 下载 loader，再写 boot 分区）：

```bash
sudo $TOOL db rockdev/Image-rk3576_u/MiniLoaderAll.bin
sudo $TOOL di -b rockdev/Image-rk3576_u/boot.img   # 只刷 boot 分区
sudo $TOOL rd
```

> `di` 的 `-b/-r/-s/-m` 等参数对应 boot/recovery/system/misc 语义，具体以 `upgrade_tool -h` 为准。
> Android 的 system 已被 super 动态分区取代，一般不要单独写 system，直接写 `super.img`。

---

## 6. 首次启动验证

### 6.1 ADB（推荐）

用 TypeC 线连接，系统起来后：

```bash
adb devices                       # 应看到设备
adb shell getprop ro.build.version.release   # 应输出 14
adb shell getprop ro.product.device
```

### 6.2 串口

调试串口 J6（CH340），参数 **1500000 8N1**（RK3576 默认，或 115200，以厂商为准）：

```bash
sudo minicom -D /dev/ttyUSB0 -b 1500000
```

启动后应能看到内核 logo 与 Android 桌面（HDMI/DP 接显示器）。

---

## 7. 常见问题

| 现象 | 原因 | 处理 |
|---|---|---|
| RKDevTool 一直「没有发现设备」 | 驱动未装 / 线是充电线 / 没进 Loader/Maskrom | 重装 DriverAssitant；换数据线；断电按住 REC 上电 |
| Linux `ld` 报 `No device` | 权限或 USB 未直通 | 配 udev 规则、`sudo`、VMware 里连接 Rockusb 设备 |
| 烧录中断 | 线材接触不良 / 供电不足 | 换线换口，确保 12V@2A 供电稳定 |
| 报 `size exceed ... partition size limit` | 镜像超过 GPT 分区上限 | 改 `parameter.txt` 扩大分区，或精简镜像 |
| 烧录成功但卡 logo / 不进系统 | super 动态分区损坏或 AVB 校验失败 | 整包重刷（含 vbmeta/super）；必要时 `ef` 擦除后重刷 |
| 串口无输出 | 波特率不对 / TX-RX 接反 / 没共地 | 改 1500000，交换 TX/RX，接 GND |
| 需要备份原机固件 | 防刷坏 | `sudo rkdeveloptool rfi` 看容量后 `rl 0x0 <扇区数> backup.bin` |

---

## 8. 一句话流程

```bash
# 1) 编译产出整包固件（详见 GUIDE02/GUIDE03）
cd rk3576_android14_v1.0/
source build/envsetup.sh && lunch rk3576_u-userdebug && ./build.sh -UKAu

# 2) 板子进 Loader/Maskrom（TypeC 接 J8，断电按住 REC 上电）
lsusb | grep -i 2207

# 3) 整包烧录
sudo ./rkbin/tools/upgrade_tool uf rockdev/Image-rk3576_u/update.img
sudo ./rkbin/tools/upgrade_tool rd

# 4) 启动验证
adb devices          # 或串口 1500000 看日志
```
