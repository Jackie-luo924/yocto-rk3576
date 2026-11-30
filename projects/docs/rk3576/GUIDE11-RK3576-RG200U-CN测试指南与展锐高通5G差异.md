# GUIDE11-RK3576-RG200U-CN 测试指南与展锐/高通 5G 平台差异

| 项目 | 内容 |
|------|------|
| 文档版本 | v1.0 |
| 日期 | 2026-11-23 |
| 状态 | 测试指南（软件已集成，待上板实测） |
| 目标硬件 | RK3576 IDO-EVB7608-V1B + Quectel RG200U-CN Mini PCIe（5G NR Sub-6GHz） |
| 目标系统 | Android 14（`rk3576_u-userdebug`），Kernel 6.1.99 |
| 前置文档 | [GUIDE10-RG200U-CN 模块 Bring Up 指南](GUIDE10-RK3576-RG200U-CN模块BringUp指南.md) |
| 关联文档 | [GUIDE03-Android14-Docker 编译](GUIDE03-RK3576-Android14-Docker编译指南.md)、[GUIDE06-Android 镜像烧录](GUIDE06-RK3576-Android镜像烧录指南.md)、[PLAN02-4G5G-WAN 网关设计](../architecture/PLAN02-RK3576-4G5G-WAN网关设计.md) |

---

## 0. 本文定位

- **第一章 ~ 第五章**：怎么测 RG200U。按"从 USB 到 App 上网"分六级台阶，每级给出命令、期望输出、失败判据。
- **第六章**：展锐（UNISOC）与高通（Qualcomm）5G 平台的差异，分"硬件/协议面"和"Android 系统面"两块。
- 软件改动（内核 CDC、EthernetService 正则 overlay、AT 配置）不在这里重复，见 [GUIDE10](GUIDE10-RK3576-RG200U-CN模块BringUp指南.md)。

> 一句话记住差异：**RG200U-CN 是展锐平台，数据面是一块普通以太网卡 `usb0`，走 EthernetService；高通 5G 模组数据面是 QMI/RmNet 的 `wwan0`，走 RIL/`quectel-CM`。二者在 Android 里是两套完全不同的接入路径。**

---

## 一、测试前固定条件

| 项 | 要求 | 确认方法 |
|----|------|----------|
| 固件 | 已包含 `CONFIG_USB_NET_CDCETHER=y` 与新 overlay | 见 1.1 |
| 硬件 | 天线已接、SIM 已插、3.3V 供电 ≥2A | 目视 + 原理图 |
| 上位机 | 能 `adb connect 192.168.0.70:5555` | `adb devices` |
| 工具 | `lsusb`、`microcom`、`ip`、`dumpsys`、`curl`、`iperf3`（可选） | 系统自带/`busybox` |

### 1.1 确认固件已带模组支持

```bash
adb root
# 内核是否带 ECM/NCM（跑起来才准）
adb shell 'ls /sys/bus/usb/drivers | grep -E "cdc_ether|cdc_ncm|rndis_host"'

# EthernetService 是否把 usb0 当以太网（模组拨号后再看，见 L6）
adb shell 'dumpsys connectivity | grep -i -E "usb0|ETHERNET"'
```

若 `cdc_ether` 不存在，说明烧的还是旧内核，先按 GUIDE10 §4/§8 重编 `boot.img`。

---

## 二、六级台阶验收

> 原则：**上一级不过，不要往下测**。模组问题 90% 在 L1~L4。

### L1 USB 枚举

```bash
adb shell lsusb
# 期望含：Bus 00x Device 00y: ID 2c7c:0900

adb root && adb shell 'cat /sys/kernel/debug/usb/devices | grep -A4 2c7c'
adb shell 'dmesg | grep -i -E "usb .*new .*device|2c7c|cdc_ether|rndis" | tail -20'
```

| 判据 | 含义 |
|------|------|
| 出现 `2c7c:0900` | USB 物理链路 OK，进入 L2 |
| 完全没有 | 查 3.3V、D+/D- 是否反接、模组是否接在 Host 口、`W_DISABLE#` 是否悬空 |
| 枚举后立刻断开 | 供电峰值不足，重点查 3.3V |

### L2 串口节点

```bash
adb shell 'ls -l /dev/ttyUSB*'
# 期望至少 3 个，权限 crw-rw---- radio radio
```

`0x0900` 的典型映射（不同固件可能漂移）：

| 节点 | 用途 |
|------|------|
| `/dev/ttyUSB1` | Log |
| `/dev/ttyUSB2` | **AT 命令**（首选） |
| `/dev/ttyUSB3` | Modem |
| `/dev/ttyUSB4` | GNSS |

### L3 AT 链路

```bash
adb shell
microcom -s 115200 /dev/ttyUSB2
```

进去先关回显，再发基本命令：

```text
ATE0
AT
ATI          # 期望含 RG200U / Quectel
```

| 判据 | 含义 |
|------|------|
| 回 `OK` | AT 链路通 |
| 无回显 | 换 `ttyUSB0..4` 逐个试；确认 115200 8N1、无硬件流控 |
| 全是乱码 | 波特率错，试 9600/921600 |

> 也可以用两个终端：一个 `cat /dev/ttyUSB2 &` 保持读，另一个 `printf 'AT\r' > /dev/ttyUSB2`。

### L4 SIM / 信号 / 注册

```text
AT+CPIN?        → +CPIN: READY
AT+CSQ          → +CSQ: <rssi>,<ber>   （rssi 不能是 99）
AT+COPS?        → 已选运营商
AT+CEREG?       → +CEREG: 0,1 或 0,5（1=本地注册，5=漫游）
AT+C5GREG?      → +C5GREG: 0,1 或 0,5
AT+QCFG="usbnet"→ 期望 1（ECM）
AT+QCFG="nat"   → 期望 1（路由模式）
```

| 现象 | 原因 |
|------|------|
| `+CPIN: SIM not inserted` | SIM 未插好，或 8/10/12/14 脚未引出 |
| `+CME ERROR: 10`(SIM not inserted) | 同上 |
| `CSQ=99` 且注册失败 | 天线未接、频段不匹配、卡欠费/被锁 |
| 注册上但 `usb0` 无 IP | 未拨号或 `nat` 配错 |

### L5 拨号与 `usb0` 地址

首次或换卡后执行（`op=3` 会保存，之后重启自动重拨）：

```text
AT+QICSGP=1,1,"cmnet","","",0
AT+QNETDEVCTL=1,3,1
```

| 运营商 | APN |
|--------|-----|
| 移动 | `cmnet` |
| 联通 | `3gnet` / `uninet` |
| 电信 | `ctnet` |
| 物联网卡/专网 | 以卡商提供为准 |

等待 3~10 秒（模组内部 DHCP）：

```bash
adb shell 'ip link show usb0'
adb shell 'ip addr show usb0'      # 期望有 inet 地址（nat=1 时是 192.168.x.x）
adb shell 'ip route'
adb shell 'ping -I usb0 -c 4 223.5.5.5'
adb shell 'ping -I usb0 -c 4 www.baidu.com'   # 验证 DNS
```

| 判据 | 含义 |
|------|------|
| `usb0` 存在且有 IPv4 | 拨号成功 |
| 有 IP 但 ping 不通 | APN 错 / 卡绑定 / `nat` 与驱动不匹配 |
| 能 ping IP 不能解析域名 | DNS 未下发，见 L6 |

### L6 Android 网络

```bash
adb shell 'dumpsys connectivity | grep -i -E "usb0|ETHERNET"'
adb shell 'logcat -d | grep -i -E "EthernetTracker|IpClient|usb0" | tail -40'
```

| 判据 | 含义 |
|------|------|
| 出现 `TRANSPORT_ETHERNET` 且 `CONNECTED` | Android 已把 `usb0` 当可用网络 |
| 只有 `usb0` 但没有 Ethernet network | overlay 未生效，回 GUIDE10 §6 |
| 已连接但 App 报无网 | 网络验证失败/DNS/仍有 WiFi 抢默认路由 |

最终确认（关掉 WiFi 更能说明问题）：

```bash
adb shell 'svc wifi disable'
adb shell 'curl -s -m 10 -o /dev/null -w "%{http_code}\n" https://www.baidu.com'
adb shell 'dumpsys connectivity | grep -i "Active default network"'
```

---

## 三、专项测试

### 3.1 吞吐

```bash
# RK3576 侧做客户端（PC/云主机做服务端）
adb shell 'curl -o /dev/null -w "down=%{speed_download} B/s\n" http://<server>/100MB.bin'
# 或 iperf3（需自备二进制）
adb shell 'iperf3 -c <server> -t 10 -P 4'
```

参考量级：USB 2.0 模组实际 TCP 下行通常 100~250 Mbps，上行 30~80 Mbps，5G 信号好时更高。
低于 50 Mbps 先查信号（`AT+CSQ`、`AT+QENG="servingcell"`）和 APN。

### 3.2 掉线重连

```text
AT+CFUN=0     # 关射频
AT+CFUN=1     # 开射频
```

观察 `usb0` 是否在 30 秒内恢复 IP；若需手工再拨，说明 `state` 不是 1 或 `op` 不是 3。

### 3.3 冷启动自愈

```bash
adb reboot
# 等 60~90 秒
adb shell 'ip addr show usb0'
adb shell 'getprop sys.boot_completed'
```

判据：无需任何人工命令，`usb0` 自动拿到 IP 并能 ping 通。

### 3.4 长时间稳定性

```bash
# 每 60 秒记录一次，连续 24h
adb shell 'while true; do date; ping -I usb0 -c 3 223.5.5.5 | tail -2; sleep 60; done' > /tmp/5g-stab.log
```

关注：丢包率、`usb0` 是否消失、IP 是否变化、模组是否复位。

### 3.5 不影响已有 eAVB 网络

```bash
adb shell 'ip addr'                       # eth0/eth1/br0 仍在
adb shell 'dumpsys connectivity | grep -c eth0'   # 期望 0（未接管）
```

### 3.6 WiFi 与 5G 共存

两网同时在线时，Android 默认网络按评分选择（通常 WiFi 优先）。
需要强制走 5G 时用 `curl --interface usb0` 或 `ping -I usb0` 验证；系统级切换需在设置里断开 WiFi。

---

## 四、测试记录表

| 项 | 结果 | 备注 |
|----|------|------|
| 固件版本 / md5 | | |
| L1 `2c7c:0900` | | |
| L2 ttyUSB 数量 | | |
| L3 AT 口节点 | | |
| L4 CPIN / CSQ / CEREG | | |
| L5 usb0 IP / 网关 | | |
| L5 ping IP / 域名 | | |
| L6 TRANSPORT_ETHERNET | | |
| 下行 / 上行速率 | | |
| 掉线重连耗时 | | |
| 冷启动自愈 | | |
| 24h 丢包率 | | |

---

## 五、失败定位速查

| 层级 | 典型现象 | 先查 |
|------|----------|------|
| L1 | 无 `2c7c:0900` | 供电、USB 走线、`W_DISABLE#` |
| L2 | 无 ttyUSB | PID 是否 0x0900；`dmesg \| grep option` |
| L3 | AT 不回 | 串口号、波特率、流控 |
| L4 | CPIN 失败 / CSQ=99 | SIM 走线、天线、卡状态 |
| L5 | 有 usb0 无 IP | `nat`/`usbnet` 配置、重新 `QNETDEVCTL=1,3,1` |
| L5 | 有 IP 不通 | APN、物联网卡绑定、`ip route` |
| L6 | App 无网 | overlay 正则、网络验证、WiFi 抢路由 |

完整排障表见 [GUIDE10 §11](GUIDE10-RK3576-RG200U-CN模块BringUp指南.md)。

---

## 六、展锐（UNISOC）vs 高通（Qualcomm）5G 平台差异

### 6.1 平台与代表型号

| 维度 | 展锐（UNISOC） | 高通（Qualcomm） |
|------|----------------|------------------|
| 基带芯片 | 唐古拉 V510 / V516、T760 / T750 | SDX55 / SDX62 / SDX65 |
| Quectel 代表型号 | RG200U-CN、RG500U-CN、RM500U-CN | RM500Q-GL、RM520N-GL、RM521F |
| USB VID | `2c7c` | `2c7c` |
| USB PID | RG200U/RG500U/RM500U 系常见 `0900` | 因平台/固件不同（如 `0800`），以 `lsusb` 为准 |
| 数据面形态 | **ECM / RNDIS / NCM**（标准以太网） | **QMI/RmNet**（`wwan0` + `/dev/cdc-wdm0`），也可 MBIM / ECM / RNDIS |
| 用户态拨号 | 模组内部拨号（`AT+QNETDEVCTL`） | 主机侧拨号（`quectel-CM`）或 RIL 发起 data call |
| Android 接入 | **EthernetService**（`TRANSPORT_ETHERNET`） | **RIL / Telephony**（`TRANSPORT_CELLULAR`） |
| 短信 / 语音 | 数据模组定位，无语音通道 | 需 RIL + 语音硬件通道 |

### 6.2 数据面：最本质的差异

```text
展锐（RG200U）                         高通（RM500Q/RM520N）
──────────────                         ──────────────────────
AT 口 ttyUSB2  ──控制──┐                /dev/cdc-wdm0 ──QMI 控制──┐
                        ├─ 模组内部拨号                          ├─ 主机侧 quectel-CM / RIL 拨号
usb0 (cdc_ether) ──数据─┘                wwan0 (qmi_wwan) ──数据──┘
        │                                        │
   EthernetService                          Telephony/RIL
   (DHCP + 验证)                            (netd + DataConnection)
```

- 展锐把"拨号"放进模组：主机只要拿到 DHCP 地址就能用，**控制面（AT）与数据面（以太网）完全解耦**。
- 高通是"控制/数据分离但都在主机侧"：QMI 通道负责建链、下发 IP/路由/DNS，`wwan0` 只承载数据。所以**没有 `quectel-CM` 或 RIL，`wwan0` 永远不会有地址**。

### 6.3 拨号方式对比

| 步骤 | 展锐 | 高通 |
|------|------|------|
| 选形态 | `AT+QCFG="usbnet",1`（ECM） | `AT+QCFG="usbnet",0`（QMI） |
| NAT | `AT+QCFG="nat",1` | 通常不需要（IP 由核心网直接下发到 `wwan0`） |
| APN | `AT+QICSGP=1,1,"cmnet","","",0` | `quectel-CM -s cmnet` 或 RIL 的 APN 配置 |
| 拨号 | `AT+QNETDEVCTL=1,3,1` | `quectel-CM` 常驻 / RIL `setupDataCall` |
| 地址 | 模组 DHCP 分配（`nat=1` 时是私网） | QMI 下发（多为公网或运营商内网地址） |

> **重要坑**：`AT+QCFG="usbnet"` 的取值**两平台不一样**。
> 展锐：`1`=ECM、`3`=RNDIS、`5`=NCM；
> 高通：`0`=QMI、`1`=ECM、`2`=MBIM、`3`=RNDIS。
> 把高通的 `0` 抄到 RG200U 上会直接报错，反之把 `1` 抄到高通上会拿到一块没有地址的 ECM 网卡。以各自 AT 手册为准。

### 6.4 Android 侧差异（落地时最容易被忽略）

| 维度 | 展锐 `usb0` 方案 | 高通 QMI/RIL 方案 |
|------|------------------|-------------------|
| 网络类型 | `TRANSPORT_ETHERNET` | `TRANSPORT_CELLULAR` |
| 系统服务 | `EthernetService` + `IpClient`（DHCP） | `Telephony` + `DataConnection` + `netd` |
| 是否要 vendor RIL | **不需要** | **需要**，且必须匹配 Android 版本（Android 13+ 为 AIDL Radio HAL） |
| 需要改的位置 | 内核 CDC 驱动 + `config_ethernet_iface_regex` | RIL 库 + `radio` HAL 配置 + APN 配置 + SELinux |
| SIM 状态/信号上报 | 无（只能读 AT） | 有（`TelephonyManager`、`SignalStrength`） |
| 短信 / 语音 | 不支持 | 支持（需 RIL 与语音通道） |
| 流量统计口径 | 按 `usb0` 统计，通常**不计入"移动数据"** | 由 Telephony 统计，符合运营商口径 |
| 默认网络选择 | 与 WiFi 按评分竞争，Ethernet 常被 WiFi 压制 | 由 Telephony 策略管理，可设移动数据优先 |
| 网络验证 | 走 Ethernet 的 captive portal 校验 | 走 Cellular 的 validation |
| 调试入口 | AT + `dumpsys connectivity` + `logcat EthernetTracker` | RIL log + `dumpsys telephony.registry` + QXDM |
| 省电 | 无 RIL 常驻，几乎无额外唤醒 | RIL 常驻、有 wake lock |
| 典型翻车点 | overlay 没生效 → App 认为无网络 | RIL 版本不匹配 → 一直"无服务" |

#### 6.4.1 为什么"展锐方案更省事"

Android 原生就支持以太网（`EthernetService`），展锐模组把 5G 变成一块普通网卡，所以：

1. 不需要 vendor RIL，不需要 AIDL Radio HAL 适配；
2. 不需要处理 `DataConnection`/`ApnSetting`/`TelephonyRegistry`；
3. 升级 Android 大版本时几乎不用动模组相关代码。

代价是：**没有 SIM 状态、信号格、短信、语音，流量也不计入移动数据**。如果是"网关/盒子"形态，这些本来也不需要。

#### 6.4.2 为什么"高通方案更完整但更重"

高通模组配合官方 Android RIL 后，能拿到完整的 Telephony 能力（信号、短信、语音、运营商数据统计、eSIM 等），但：

1. RIL 库与 Android 版本强绑定，Android 14 必须用对应版本的 AIDL RIL；
2. 需要 `radio` HAL、`rild`、`vendor.qti` 等一整套 vendor 组件；
3. 调试链路长（RIL log → QXDM），出问题定位成本高。

#### 6.4.3 如果非要在 Android 上用高通模组又不想上 RIL

可以退回 **MBIM 或 ECM/RNDIS** 形态，把它当以太网用（和展锐一样的路子）：

```text
AT+QCFG="usbnet",2     # MBIM → wwan0，需要 mbim-network
# 或
AT+QCFG="usbnet",1     # ECM → usb0，需要模组侧拨号能力/QMI 辅助
```

但高通固件在 ECM/RNDIS 下的拨号能力不如展锐直白，通常仍需 `quectel-CM` 或 `mbim-network` 辅助，且上网稳定性不如原生的 QMI/RIL 路径。**这也是本仓库给 RG200U 选择 ECM 方案、而不用"高通式 QMI"的根本原因。**

### 6.5 固件升级与诊断工具差异

| 用途 | 展锐 | 高通 |
|------|------|------|
| 刷机工具 | Quectel 提供的展锐平台刷机工具（ResearchDownload/UniFlash 系）+ `.pac` 包 | QFIL / QFlash（EDL 9008）+ `.mbn`/`rawprogram.xml` |
| 进入刷机模式 | 按厂商指引（通常 AT 命令或测试点） | `AT+QFASTBOOT` 或短接进 EDL |
| 抓日志 | `ttyUSB1` log 口 + `AT+QCFG="dbgctl"` | QXDM / `AT+QCFG="dbgctl"` + diag 口 |
| 常用诊断 | `AT+QENG="servingcell"`、`AT+QCAINFO` | `AT+QENG="servingcell"`、QXDM 抓空口 |

> 刷机包与工具版本必须与模组固件分支严格对应，跨版本刷写有变砖风险，务必先向 Quectel FAE 确认。

### 6.6 选型建议

| 需求 | 建议 |
|------|------|
| 只要数据上网，Android 快速落地 | **展锐 + ECM（`usb0`）**，即本文方案 |
| 需要短信/语音/运营商级流量统计/eSIM | 高通 + 官方 Android RIL |
| 需要公网 IP | 展锐 `nat=0` 网卡模式，或高通 QMI 直通 |
| 需要长期稳定、少维护 | 展锐以太网方案，升级 Android 不用重做模组适配 |

---

## 七、参考

### 7.1 仓库内文件

- [GUIDE10-RG200U-CN 模块 Bring Up 指南](GUIDE10-RK3576-RG200U-CN模块BringUp指南.md)
- [rk3576.config](../../Android14/kernel-6.1/arch/arm64/configs/rk3576.config)
- [Connectivity overlay config.xml](../../Android14/device/rockchip/rk3576/overlay/packages/modules/Connectivity/service/ServiceConnectivityResources/res/values/config.xml)
- [PLAN02-4G5G-WAN 网关设计](../architecture/PLAN02-RK3576-4G5G-WAN网关设计.md)

### 7.2 Quectel 文档

- 《Quectel_RG200U&Rx500U 系列_AT 命令手册》
- 《Quectel_RG200U-CN&Rx500U-CN_网卡拨号应用指导》
- 《Quectel_RGx00U&RM500U 系列_USBnet&Ethernet 呼叫应用指导》
- 《UMTS/HSPA+/LTE/5G 模块系列_Linux USB 驱动用户指导》
- 《Quectel_RM500Q&RM520N 系列_AT 命令手册》（用于对比高通平台取值）
