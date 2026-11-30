# GUIDE10-RK3576-RG200U-CN 模块 Bring Up 指南

> 目标：在 RK3576（IDO-EVB7608-V1B，Android 14）上把 Quectel **RG200U-CN Mini PCIe（USB 2.0）**
> 从"插上不识别"带到"Android 显示以太网并正常上网"。

| 项目 | 内容 |
|------|------|
| 文档版本 | v1.0 |
| 日期 | 2026-11-22 |
| 状态 | 指南（硬件走线需以 EVB7608 原理图复核） |
| 目标硬件 | RK3576 IDO-EVB7608-V1B + Quectel RG200U-CN Mini PCIe（5G NR Sub-6GHz） |
| 目标系统 | Android 14（`rk3576_u-userdebug`），Kernel 6.1.99 |
| 模块 VID/PID | `2c7c:0900`（RG500U / RG200U / RM500U 系列共用） |
| 数据接口 | USB 2.0（`usb0`），**不是** QMI/`wwan0` |
| 上级文档 | [README](../README.md) |
| 关联文档 | [PLAN02-4G5G-WAN网关设计](../architecture/PLAN02-RK3576-4G5G-WAN网关设计.md)、[PLAN03-无显示5G远程桌面设计](../architecture/PLAN03-RK3576-无显示5G远程桌面设计.md)、[GUIDE03-Android14-Docker编译](GUIDE03-RK3576-Android14-Docker编译指南.md)、[GUIDE06-Android镜像烧录](GUIDE06-RK3576-Android镜像烧录指南.md) |
| 图表语言 | PlantUML / ASCII |

---

## 0. 结论先行（TL;DR）

Android 14 上**不要按高通模组的 QMI/RIL/`wwan0` 路径做**。RG200U-CN 是展锐平台，
官方 USB 驱动只提供 ECM / RNDIS / NCM 三种网卡形态，数据接口是 **`usb0`**。

最小落地路径：

1. 硬件确认 Mini PCIe 的 USB D+/D-、3.3V、SIM、天线；
2. 内核二选一：**ECM**（补 `CONFIG_USB_NET_CDCETHER=y`，推荐）或 **RNDIS**（现内核已支持，零改动）；
3. 让 Android 的 EthernetService 接管 `usb0`（改以太网接口正则，这是 Android 侧最关键的一步）；
4. 通过 AT 口一次性配置 `AT+QCFG="usbnet"`、`AT+QCFG="nat"`、`AT+QICSGP`、`AT+QNETDEVCTL=1,3,1`；
5. `AT+CFUN=1,1` 让模组重启生效，`usb0` 通过 DHCP 拿到地址；
6. 按 §9 的六个台阶逐级验收。

**不需要**做 RIL、不需要 `wwan0`、不需要 `quectel-CM`。

---

## 1. 为什么不是 `wwan0` / RIL（对 PLAN02、PLAN03 的修正）

PLAN02/PLAN03 中"USB → wwan0（WAN）"和"优先走 Android RIL/QMI"的表述，是按高通系模组
（RM500Q/RM520N 等）写的。RG200U-CN 的实际能力不同：

| 依据 | 结论 |
|------|------|
| Quectel《UMTS/HSPA+/LTE/5G 模块 Linux USB 驱动用户指导》接口表 | RG200U 系列只有 **ECM/RNDIS/NCM**，没有 QMI_WWAN/GobiNet 条目 |
| RG200U-CN 网卡拨号应用指导 | `AT+QCFG="usbnet"` 只列出 **1/3/5**（ECM/RNDIS/NCM），没有 QMI（RmNet）选项 |
| 本仓库 Android 14 | 无任何 Quectel RIL 集成；RG200U 规格书标注的 Android USB 驱动支持为 4.x~12.x，Android 14 新集成需要 AIDL Radio HAL，需向 Quectel 单独确认 |
| 语音/短信 | RG200U-CN 为数据模组定位，Mini PCIe 版本无语音通道 |

所以本文的权威结论是：

- **数据面**：`usb0`（ECM/RNDIS），由 Android **EthernetService + ConnectivityService** 管理；
- **控制面**：AT 口（`/dev/ttyUSB2`，以实测为准）；
- **不出现** `wwan0`、`/dev/cdc-wdm0`、`quectel-CM`；
- 若后续确实要通话/短信，必须单独取得 Quectel 的 **Android 14 AIDL RIL** 与 vendor 配置，
  本文不覆盖。

> 阅读 PLAN02 的 NAT 章节时，请把命令中的 `wwan0` 全部替换为 `usb0`。

---

## 2. 数据通路与模式选择

```plantuml
@startuml RK3576-RG200U-DataPath
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

cloud "运营商 5G/LTE" as NET
component "RG200U-CN\nMini PCIe / USB2.0" as MDM
component "RK3576 (Android 14)\nusb0 + EthernetService" as RK

NET <--> MDM : 5G NR 空口
MDM <--> RK : USB 2c7c:0900
@enduml
```

| 目标模式 | `AT+QCFG="usbnet",N` | 内核驱动 | 接口名 | 内核配置 | 本文建议 |
|----------|----------------------|----------|--------|----------|----------|
| **ECM** | `1` | `cdc_ether` | `usb0` | `CONFIG_USB_NET_CDCETHER=y` | **首选**（标准 CDC，长期稳定） |
| **RNDIS** | `3` | `rndis_host` | `usb0` | `CONFIG_USB_NET_RNDIS_HOST=y`（已开） | 备选（不想改内核时用） |
| NCM | `5` | `cdc_ncm` | `usb0` | `CONFIG_USB_NET_CDC_NCM=y` | 可选，Android 侧同样走以太网 |
| MBIM | `2` | `cdc_mbim` | `wwan0` | `CONFIG_USB_NET_CDC_MBIM=y`（已开） | 不推荐（RG200U 文档未列出，Android 也无 MBIM 管理组件） |
| QMI/RmNet | 无此取值 | `qmi_wwan` | `wwan0` | — | **该模组不支持** |

拨号模式（`AT+QCFG="nat"`）：

| 值 | 模式 | 上位机拿到的地址 | 建议 |
|----|------|------------------|------|
| `0` | 网卡模式 | 运营商分配的公网/核心网地址 | 需要公网 IP 时用 |
| `1` | **路由模式** | 模组内部分配的私网地址，由模组做 NAT | **推荐**（Android 侧最稳） |
| `2` | 网桥模式 | 模组内部 LAN 地址 | 有 Ethernet 网卡时才有意义 |

---

## 3. 硬件检查（先做，别急着改软件）

### 3.1 Mini PCIe 关键引脚

| 引脚 | 信号 | 说明 |
|------|------|------|
| 2 / 24 / 52 | 3.3V | 模组主供电，必须全部连接 |
| 8 | UIM_PWR | SIM 卡供电（1.8V/3.0V 自适应） |
| 10 | UIM_DATA | SIM 数据 |
| 12 | UIM_CLK | SIM 时钟 |
| 14 | UIM_RESET | SIM 复位 |
| 20 | W_DISABLE# | 低电平使能射频；悬空/拉高会"能枚举但不注册" |
| 22 | PERST# | 模组复位，按载板设计上拉/驱动 |
| 36 | USB D+ | 必须接到 RK3576 的 USB Host |
| 38 | USB D- | 必须接到 RK3576 的 USB Host |

> 以 EVB7608 原理图为准复核；不同载板对 20/22 脚的处理不同。

### 3.2 供电与天线

- 5G 模组发射瞬间电流是安培级，**3.3V 轨要留 ≥2A 余量**，不要和屏/摄像头共用弱 LDO；
- **先接天线再上电**，空载发射可能损坏模组；
- 至少接主集天线；有分集/ MIMO 条件时全部接上，否则速率和注册稳定性都会变差。

### 3.3 SIM

- Mini PCIe 标准本身不带 SIM，SIM 必须由载板引出到 8/10/12/14 脚，或使用模组板载卡座（以实物为准）；
- 物联网卡确认未过期、未绑定其它 IMEI；
- 上电后用 `AT+CPIN?` 验证，返回 `+CPIN: READY` 才算通。

### 3.4 确认 USB 走线到 RK3576 哪一路

当前 `ido-evb7608-v1b.dtsi` 中：

| 控制器 | 模式 | 说明 |
|--------|------|------|
| `usb_drd0_dwc3` | `otg` | Type-C 角色切换，默认不做 Host |
| `usb_drd1_dwc3` | `host` | 已经是 Host，Mini PCIe 槽若接这一路则**无需改 DTS** |

判定方法（模组上电后）：

```bash
adb shell lsusb
adb shell cat /sys/kernel/debug/usb/devices   # 需要 root
adb shell dmesg | grep -i -E "usb.*new .*device|2c7c"
```

- 若 `lsusb` 出现 `2c7c:0900`，说明 USB 物理链路已通；
- 若完全没有枚举，先查 3.3V、D+/D- 是否接反、W_DISABLE#/PERST# 电平，再查走线接到哪一路。

> **M.2 转 Mini PCIe 的警告**：M.2 M-key 通常只引 PCIe，不引 USB 2.0。
> 若用 M.2 转接板，必须确认转接板把 Mini PCIe 的 36/38 脚映射到了 M.2 的 USB 引脚；
> 否则只能走 PCIe 方案（本文不覆盖）。

---

## 4. 内核配置

### 4.1 当前基线（已核实）

Android 内核配置由三部分合并：

- `kernel-6.1/arch/arm64/configs/rockchip_defconfig`
- `kernel-6.1/arch/arm64/configs/android-14.config`
- `kernel-6.1/arch/arm64/configs/rk3576.config`（板级增量，见 `device/rockchip/rk3576/BoardConfig.mk`）

现有相关项：

| 配置 | 状态 | 用途 |
|------|------|------|
| `CONFIG_USB_USBNET=y` | 已开 | usbnet 框架 |
| `CONFIG_USB_NET_RNDIS_HOST=y` | 已开 | RNDIS → `usb0` |
| `CONFIG_USB_NET_CDC_MBIM=y` | 已开 | MBIM（本模组不推荐） |
| `CONFIG_USB_NET_QMI_WWAN=y` | 已开 | 高通 QMI（本模组不用） |
| `CONFIG_USB_SERIAL_OPTION=y` | 已开 | AT/DIAG/Modem 串口 |
| `CONFIG_USB_ACM=y` | 已开 | ACM 串口 |
| `CONFIG_USB_NET_CDCETHER=y` | **缺失** | ECM → `usb0` |
| `CONFIG_USB_NET_CDC_NCM=y` | **缺失** | NCM → `usb0` |

`option` 驱动已包含 `2c7c:0900` 匹配项（源码注释写作 RM500U-CN，但同 PID 覆盖 RG200U），
因此 AT 口不需要改驱动。

### 4.2 修改（ECM 首选）

编辑 [rk3576.config](../../Android14/kernel-6.1/arch/arm64/configs/rk3576.config)：

```text
CONFIG_USB_NET_CDCETHER=y
CONFIG_USB_NET_CDC_NCM=y
```

只走 RNDIS 时可以不改内核，但长期建议补 ECM。

### 4.3 可选：模组 PID 不是 0x0900

若固件枚举出的 PID 是 `0x0901` / `0x0902` 等，`option` 不会自动绑定 AT 口。先在
`dmesg` 确认 PID，再在 `drivers/usb/serial/option.c` 的设备表中按同样格式补一行，
或让供应商提供匹配的固件。

### 4.4 编译后验证

```bash
grep -E "CONFIG_USB_NET_CDCETHER|CONFIG_USB_NET_CDC_NCM|CONFIG_USB_NET_RNDIS_HOST" \
  out/target/product/rk3576_u/obj/KERNEL_OBJ/.config
```

（若该路径不存在，以实际 `KERNEL_OBJ` 目录为准。）

---

## 5. DTS / USB 控制器

### 5.1 什么都不用改的情况

Mini PCIe 槽的 USB 接到 `usb_drd1_dwc3`，且载板 3.3V 常开 —— 当前 DTS 已是 Host，
**不需要改 DTS**。

### 5.2 槽位接在 OTG0 上

只能在板级 DTS 覆盖（示例，加到 `ido-evb7608-v1b.dtsi` 或产品 DTS）：

```dts
&usb_drd0_dwc3 {
	dr_mode = "host";
	/delete-property/ usb-role-switch;
};
```

改完需要重新编译 DTB/DTBO，并确认 Type-C 角色切换不再抢占该控制器。

### 5.3 3.3V 由 GPIO 控制

若载板用负载开关控制 Mini PCIe 的 3.3V，增加一个 `regulator-fixed` 并保持常开（示例）：

```dts
vcc3v3_mpcie: vcc3v3-mpcie {
	compatible = "regulator-fixed";
	regulator-name = "vcc3v3_mpcie";
	regulator-min-microvolt = <3300000>;
	regulator-max-microvolt = <3300000>;
	gpio = <&gpio0 RK_PB0 GPIO_ACTIVE_HIGH>;
	enable-active-high;
	regulator-always-on;
};
```

> GPIO 编号必须按原理图填写，不要照抄。

### 5.4 关于 `pcie0`

当前 `ido-evb7608-v1b.dtsi` 已使能 `pcie0`（`reset-gpios = <&gpio0 RK_PC6 ...>`）。
如果 Mini PCIe 转接板只走 USB，`pcie0` 扫不到设备是正常的，不影响 USB 枚举；
不要因为"没扫到 PCIe"就反复改 `pcie0`。

---

## 6. Android 侧接入（`usb0` → EthernetService）

### 6.1 为什么必须改这一处

Android 14 的 `EthernetTracker` 只管理名字匹配
`config_ethernet_iface_regex` 的接口，且该资源来自
**Connectivity 模块**（`com.android.connectivity.resources`），不是 `framework-res`：

- 默认值：`eth\d`
- 本仓库现有 overlay：`dummy\d+`（为了让 eAVB 的 `eth0/eth1/br0` 不被 EthernetService 接管）

因此即使 `usb0` 已经拿到 IP，Android 也不会把它当作以太网网络，App 仍会认为"无网络"。

### 6.2 推荐改法：新增 Connectivity 资源 overlay

新建：

```text
device/rockchip/rk3576/overlay/packages/modules/Connectivity/service/ServiceConnectivityResources/res/values/config.xml
```

内容：

```xml
<?xml version="1.0" encoding="utf-8"?>
<resources>
    <!-- 保留 dummy（eAVB 的 eth/br0 不接管），额外接管 modem 的 usb0 -->
    <string translatable="false" name="config_ethernet_iface_regex">dummy\\d+|usb\\d</string>
</resources>
```

该 overlay 路径与已有 car overlay 的写法一致，会随 `DEVICE_PACKAGE_OVERLAYS` 生效。

### 6.3 备选改法：直接改 AOSP 资源

若 overlay 未生效，直接改：

```text
packages/modules/Connectivity/service/ServiceConnectivityResources/res/values/config.xml
```

把 `config_ethernet_iface_regex` 从 `eth\d` 改为 `dummy\d+|usb\d`。

> 这里改的是 AOSP 文件，升级基线时会被覆盖；能用 overlay 就不要用这个方案。

### 6.4 为什么不要"手动配 IP"

绕过 EthernetService 手动 `ip addr add` + `ip route` 虽然能 ping 通，但：

- ConnectivityService 不认为存在可用网络，App 可能报"网络不可用"；
- netd 的 fwmark/多网络路由策略不会为 `usb0` 建规则，部分 App 流量会走错口；
- DNS 需要额外通过 netd 注入。

所以正解是让 EthernetService 走标准 DHCP + 验证流程。

### 6.5 权限与 SELinux

- `/dev/ttyUSB0..9` 权限为 `0660 radio:radio`（`ueventd.rockchip.rc`），
  `adb shell` 普通用户不能直接读写，调试时先 `adb root`；
- 节点 SELinux 标签是 `usb_serial_device`（`system/sepolicy/private/file_contexts`）；
- 若加开机脚本用 `vendor_init` 写 AT 口，需要补 allow（见 §10.5）。

---

## 7. 一次性 AT 配置与拨号

### 7.1 进入 AT 口

```bash
adb root
adb shell
microcom -s 115200 /dev/ttyUSB2
```

`0x0900` 的串口映射（Quectel Linux USB 驱动用户指导，表 1）：

| USB 接口 | 节点 | 用途 |
|----------|------|------|
| 3 | `/dev/ttyUSB1` | Log |
| 4 | `/dev/ttyUSB2` | **AT 命令** |
| 5 | `/dev/ttyUSB3` | Modem |
| 6 | `/dev/ttyUSB4` | GNSS |

AT 口通常是 `ttyUSB2`，但不同固件组合可能漂移。逐个试
`/dev/ttyUSB0` ~ `/dev/ttyUSB4`，回 `OK` 的就是 AT 口。

### 7.2 配置前必查

```text
AT
ATI
AT+CPIN?
AT+CSQ
AT+CEREG?
AT+C5GREG?
AT+QCFG="usbnet"
AT+QCFG="nat"
```

判据：

- `AT+CPIN?` → `+CPIN: READY`
- `AT+CSQ` → 第一个值不是 99
- `AT+CEREG?` / `AT+C5GREG?` → 第二个参数为 `1`（已注册）或 `5`（漫游）

### 7.3 ECM 配置序列（推荐）

```text
AT+QCFG="usbnet",1
AT+QCFG="nat",1
AT+CFUN=1,1
```

等待模组重启、USB 重新枚举（`lsusb` 重新出现 `2c7c:0900`，`/dev/ttyUSB*` 重新生成），
然后重新进 AT 口：

```text
AT+QICSGP=1,1,"cmnet","","",0
AT+QNETDEVCTL=1,3,1
```

参数说明：

- `AT+QICSGP=<cid>,<context_type>,<APN>,<user>,<pass>,<auth>`
  - `context_type`：`1` IPv4，`2` IPv6，`3` IPv4v6
  - `auth`：`0` 无认证，`1` PAP，`2` CHAP，`3` PAP 或 CHAP
- `AT+QNETDEVCTL=<cid>,<op>,<state>`
  - `cid`：PDP 上下文，USB 形态一般 `1`
  - `op`：`0` 断开不保存，`1` 拨号不保存，`2` 断开并保存，`3` **拨号并保存**
  - `state`：`0` 不自动重连，`1` **自动重连**

`op=3` 会把拨号配置写进模组，模组重启后自动重拨，这是不需要开机脚本的关键。

### 7.4 RNDIS 备选序列

```text
AT+QCFG="usbnet",3
AT+QCFG="nat",1
AT+CFUN=1,1
```

重启后：

```text
AT+QICSGP=1,1,"cmnet","","",0
AT+QNETDEVCTL=1,3,1
```

### 7.5 APN

- 普通卡通常自动匹配 APN，可以先不配 `QICSGP` 直接拨号；
- 物联网卡/专网卡必须配：
  - 移动：`cmnet`
  - 联通：`3gnet` 或 `uninet`
  - 电信：`ctnet`
- 若拨号返回成功但无流量，优先核对 APN 和物联网卡绑定关系。

### 7.6 拨号后查询

```text
AT+QNETDEVCTL?
AT+QNETDEVSTATUS?
```

若 `AT+QNETDEVSTATUS?` 返回 `ERROR`，改用 `AT+QNETDEVSTATUS`（不同固件版本命令形式略有差异）。

---

## 8. 编译与烧录

### 8.1 编译环境

按 [GUIDE03](GUIDE03-RK3576-Android14-Docker编译指南.md) 进入 Docker 容器。
本项目强制 `-J2`，不要用更高并发。

### 8.2 只改内核（DTS / defconfig）

```bash
source build/envsetup.sh
lunch rk3576_u-userdebug
./build.sh -K -J2
```

产物：`out/target/product/rk3576_u/boot.img`（以及 dtb/dtbo）。

### 8.3 改系统镜像（以太网 overlay）

```bash
./build.sh -Au -J2
```

产物：`out/target/product/rk3576_u/update.img` / `super.img`。

### 8.4 烧录

按 [GUIDE06](GUIDE06-RK3576-Android镜像烧录指南.md) 用 RKDevTool 刷 `boot.img` 与系统镜像。
只验证 modem 时可先单独刷 `boot.img`，再刷系统镜像。

---

## 9. 分阶段验收

| 阶段 | 命令 | 通过判据 |
|------|------|----------|
| 1. USB 枚举 | `lsusb` | 出现 `2c7c:0900` |
| 2. 串口节点 | `ls /dev/ttyUSB*` | 至少 3 个节点 |
| 3. AT 链路 | `microcom -s 115200 /dev/ttyUSB2` | 发 `AT` 回 `OK` |
| 4. SIM/注册 | `AT+CPIN?`、`AT+CSQ`、`AT+CEREG?` | `READY`、信号非 99、注册为 1/5 |
| 5. 拨号 | `AT+QNETDEVCTL=1,3,1` 后 `ip addr show usb0` | `usb0` 存在且有 IPv4 地址 |
| 6. Android 联网 | `dumpsys connectivity`、浏览器 | 出现 `TRANSPORT_ETHERNET` 网络且可上网 |

阶段 5 的补充验证：

```bash
ip link show usb0
ip addr show usb0
ip route
ping -I usb0 -c 4 223.5.5.5
ping -I usb0 -c 4 www.baidu.com
```

阶段 6 的补充验证：

```bash
dumpsys connectivity | grep -i -E "usb0|ETHERNET"
logcat -d | grep -i -E "EthernetTracker|usb0"
```

---

## 10. 开机自启（可选）

`AT+QNETDEVCTL=1,3,1` 已把拨号配置保存在模组内，正常情况下**不需要**开机脚本。
只有在"模组掉电重启后需要主机侧自愈"或"需要每次上电强制补拨"时才加。

### 10.1 脚本

新建 `device/rockchip/rk3576/rg200u-setup.sh`：

```sh
#!/system/bin/sh
# 等待模组 AT 口就绪；不修改 usbnet（该配置已持久化）
i=0
while [ $i -lt 60 ]; do
    [ -c /dev/ttyUSB2 ] && break
    sleep 1
    i=$((i + 1))
done
[ -c /dev/ttyUSB2 ] || exit 0

printf 'AT+QNETDEVCTL=1,3,1\r' > /dev/ttyUSB2
```

### 10.2 init 服务

在 `init.rk3576.rc` 末尾追加：

```text
on property:sys.boot_completed=1
    chmod 0755 /vendor/bin/rg200u-setup.sh
    start rg200u-setup

service rg200u-setup /vendor/bin/rg200u-setup.sh
    class core
    user root
    group root
    oneshot
    seclabel u:r:vendor_init:s0
    disabled
```

### 10.3 拷贝到 vendor

在 `device/rockchip/rk3576/device.mk` 的 `PRODUCT_COPY_FILES` 中追加：

```text
$(LOCAL_PATH)/rg200u-setup.sh:$(TARGET_COPY_OUT_VENDOR)/bin/rg200u-setup.sh
```

### 10.4 确认 AT 口

脚本里写死了 `ttyUSB2`。如果实测 AT 口不是它，先改脚本，或改成遍历
`/dev/ttyUSB0..4` 探测。

### 10.5 SELinux

新建 `device/rockchip/rk3576/sepolicy_vendor/rg200u.te`：

```text
allow vendor_init usb_serial_device:chr_file rw_file_perms;
```

该目录已通过 `device/rockchip/common/modules/android_sepolicy.mk` 加入编译。

---

## 11. 排障表

| 现象 | 最可能原因 | 处理 |
|------|------------|------|
| `lsusb` 完全没有 `2c7c:0900` | 3.3V 不足 / D+ D- 反接 / USB 未接到 Host / W_DISABLE# 悬空 | 查原理图与供电；先接天线再上电 |
| 能枚举但没有任何 `ttyUSB` | PID 不匹配，`option` 未绑定；或接口被其它驱动抢占 | `dmesg \| grep -i option`；核对 PID；补 `option.c` 设备表 |
| 有 `ttyUSB` 但 AT 不回 | 选错串口 / 波特率 / 流控 | 逐个试 `ttyUSB0..4`，`115200 8N1`，不要开硬件流控 |
| `AT+CPIN?` 返回 `SIM not inserted` | SIM 未插好 / 8-14 脚未接 / 卡座电平 | 重插卡，查 SIM 走线与 1.8/3.0V |
| `AT+CSQ` 为 99 / 注册失败 | 天线未接、频段/运营商不匹配、卡欠费 | 接天线，`AT+COPS?` 查网，换卡验证 |
| 有 `usb0` 但无 IP | `nat` 模式与驱动不匹配 / 未拨号 / 模组侧 DHCP 未起 | 确认 `nat=1`，执行 `AT+QNETDEVCTL=1,3,1` |
| `usb0` 有 IP 但 ping 不通 | APN 错 / 物联网卡绑定 / 路由选错口 | 配 `QICSGP`，`ip route` 查默认路由，`ping -I usb0` |
| Android 不显示以太网 | `config_ethernet_iface_regex` 未包含 `usb\d`，或 overlay 未生效 | 按 §6 修改并重编系统镜像；`dumpsys connectivity` 复核 |
| Android 显示已连接但 App 无网 | 网络验证失败 / DNS 未下发 / 默认网络仍走 WiFi | 关 WiFi 复测；`logcat` 看 `NetworkMonitor`；必要时临时关 captive portal 验证 |
| 拨号成功几秒后掉线 | 供电峰值不足 / 信号差 / 未开自动重连 | 加强 3.3V，接天线，确认 `state=1` |
| 重启后不自动拨号 | `QNETDEVCTL` 未用 `op=3` 保存 | 重新执行 `AT+QNETDEVCTL=1,3,1` |

---

## 12. 验收清单

- [ ] Mini PCIe 3.3V、SIM、天线、USB D+/D- 已按原理图复核
- [ ] `lsusb` 出现 `2c7c:0900`
- [ ] `/dev/ttyUSB*` 生成，AT 口回 `OK`
- [ ] `AT+CPIN?` = `READY`，`AT+CSQ` 正常，`AT+CEREG?` 已注册
- [ ] `AT+QCFG="usbnet"` 与 `AT+QCFG="nat"` 符合预期
- [ ] `AT+QNETDEVCTL=1,3,1` 后 `usb0` 拿到 IPv4
- [ ] `ping -I usb0 223.5.5.5` 与域名解析均通过
- [ ] Android `dumpsys connectivity` 出现 `TRANSPORT_ETHERNET`
- [ ] 冷启动后 `usb0` 自动恢复并保持联网
- [ ] eAVB 的 `eth0/eth1/br0` 未被 EthernetService 接管

---

## 13. 参考

### 13.1 仓库内文件

- [rk3576.config](../../Android14/kernel-6.1/arch/arm64/configs/rk3576.config)
- [option.c](../../Android14/kernel-6.1/drivers/usb/serial/option.c)
- [ido-evb7608-v1b.dtsi](../../Android14/kernel-6.1/arch/arm64/boot/dts/rockchip/ido-evb7608-v1b.dtsi)
- [rk3576_u/BoardConfig.mk](../../Android14/device/rockchip/rk3576/rk3576_u/BoardConfig.mk)
- [init.rk3576.rc](../../Android14/device/rockchip/rk3576/init.rk3576.rc)
- [device.mk](../../Android14/device/rockchip/rk3576/device.mk)
- [ueventd.rockchip.rc](../../Android14/device/rockchip/common/rootdir/ueventd.rockchip.rc)

### 13.2 Quectel 文档

- 《Quectel_RG200U&Rx500U 系列_AT 命令手册》
- 《Quectel_RG200U-CN&Rx500U-CN_网卡拨号应用指导》
- 《Quectel_RGx00U&RM500U 系列_USBnet&Ethernet 呼叫应用指导》
- 《UMTS/HSPA+/LTE/5G 模块系列_Linux USB 驱动用户指导》
- 《Quectel_RG200U-CN Mini PCIe_产品规格书》

### 13.3 关键结论来源

- RG200U 系列 VID/PID 与接口映射：Linux USB 驱动用户指导，表 1
- `usbnet` / `nat` / `QICSGP` / `QNETDEVCTL` 参数：网卡拨号应用指导第 4 章
- Android 14 以太网接口正则的读取位置：
  `packages/modules/Connectivity/service-t/src/com/android/server/ethernet/EthernetTracker.java`
