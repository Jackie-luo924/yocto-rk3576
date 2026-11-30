# 任务：修复 RK3576 丢弃桥接 IPv4 流量的 netfilter 配置

> 交付给负责 RK3576（Android 14）设备侧网络配置的 agent / 同学。
> 目标：让 `192.168.1.0/24` 的 IPv4 在两个以太网口之间正常二层转发，从而打通 Jetson → STM32 的 OTA 通道（UDP 8891）。

## 1. 背景与故障现象

RK3576（Android 14，`wlan0=192.168.0.70`，USB adb 接 Windows）充当两个以太网口之间的二层转发设备：

- 端口 A：Jetson，`enp1s0 = 192.168.1.1/24`，MAC `00:04:4b:e7:34:6c`
- 端口 B：STM32F407，`192.168.1.10/24`，MAC `02:00:00:00:00:01`（静态配置）

**现象：ARP 双向正常，所有 IPv4 被丢弃。**

实测证据（Jetson 侧 tcpdump + STM32 侧以太网 DMA 接收计数）：

| 发送内容（DA 类别与源 MAC 相同） | STM32 是否收到 |
|---|---|
| 广播 ARP（ethertype 0x0806），10 帧 | ✅ 收到 10 帧（多次复现） |
| 广播 UDP IPv4（0x0800），10 / 50 / 100 帧 | ❌ 0 帧 |
| 单播 ICMP IPv4 → `02:00:00:00:00:01`，10 / 100 帧 | ❌ 0 帧 |
| 单播 UDP IPv4 → `:8891`，100 帧 @5/s | ❌ 0 帧 |
| STM32 自身每秒发出的 IPv4（发送计数在增长） | ❌ Jetson 侧一帧都抓不到 |

已排除项：

- 抓包确认 IPv4 头校验和正确（`0x3c84` / `0x3991` 均校验通过），与校验和 offload 无关
- STM32 MAC 过滤已置混杂模式（`MACFFR=0x1`）；MAC 地址寄存器正确（ARP 回复的二层源 MAC 确为 `02:00:00:00:00:01`）
- 物理链路 1000M Full，`carrier=1`
- `192.168.1.0/24` 内除 `192.168.1.10` 外无其它设备（RK3576 在该网段无三层接口）

**结论：只有对 IP 协议做解析的设备才会区别对待 ethertype 0x0806 与 0x0800，普通二层硬件交换不会。最可能是 RK3576 用 Linux 网桥桥接这两个以太口，且加载了 `br_netfilter`，使桥接 IPv4 经过 iptables 后被 DROP（ARP 非 IP，不经过 iptables，因此通过）。**

## 2. 目标

使 `192.168.1.0/24` 内的 IPv4 流量在两个以太口之间双向二层转发。

约束：

- **同一网段，纯二层转发：不要改 IP、不要加 NAT、不要加路由**
- **绝对不要动 `wlan0` / `192.168.0.x` 相关规则**，否则会切断远程访问
- **不要执行 `iptables -F` / `iptables -X` 等整体清空命令**（在 Android 上会破坏网络与 adb 连通性）
- 只做最小化定向改动，并保留回滚命令

## 3. 诊断命令（先看清现状再改）

adb 连接方式（任选其一）：USB 直连；或先在 Windows 上执行 `adb tcpip 5555`，再连接 `192.168.0.70:5555`。

```bash
adb shell getprop ro.build.version.release
adb shell ip -br addr
adb shell ip -br link
adb shell ip -d link show type bridge          # 确认哪些口在同一 bridge、bridge 名
adb shell bridge link show                     # 确认每个物理口的 master
adb shell lsmod | grep -E "br_netfilter|^bridge"
adb shell sysctl net.bridge.bridge-nf-call-iptables \
                 net.bridge.bridge-nf-call-ip6tables \
                 net.bridge.bridge-nf-call-arptables
```

防火墙规则（需要 root：先试 `adb root`，不行再试 `adb shell su -c '<cmd>'`）：

```bash
adb shell iptables -S
adb shell iptables -t nat -S
adb shell iptables -t mangle -S
adb shell iptables -S FORWARD
adb shell ebtables -L 2>/dev/null || adb shell ebtables-legacy -L
# Android 14 多数已切到 nftables；若上面 iptables 输出为空/只有极少数规则，
# 请改用下面这条看真实规则集：
adb shell nft list ruleset
```

重点关注：

1. `net.bridge.bridge-nf-call-iptables` 是否为 `1`
2. `iptables -S FORWARD` 默认策略是否为 DROP，或是否存在针对 `192.168.1.0/24`、特定 `-i`/`-o` 接口的 DROP/REJECT
3. Android 侧是否开启以太网共享/热点并引入相关规则：`adb shell dumpsys ethernet`、`adb shell dumpsys tethering`

若设备无 root、无法读写 iptables，请回报 `iptables -S` / `sysctl` 的实际输出，**不要强行修改**。

若诊断结果同时满足以下三点：两个以太口不在同一 bridge、`net.ipv4.ip_forward=0`、FORWARD/bridge 链中没有任何丢 IPv4 的规则 —— 说明 RK3576 侧不存在能解释该现象的软件过滤。此时**请停止改动并原样回报全部输出**，由我们来判断是否回到 Jetson/STM32 侧继续排查。

## 4. 修复方案（按优先级，优先方案一）

### 方案一（首选，最小改动）：让桥接 IPv4 绕过 iptables

```bash
adb shell "echo 0 > /proc/sys/net/bridge/bridge-nf-call-iptables"
adb shell "echo 0 > /proc/sys/net/bridge/bridge-nf-call-ip6tables"
```

若 `/proc/sys/net/bridge/` 不存在，说明 `br_netfilter` 未加载，本方案不适用，直接按方案二检查规则内容。

副作用：该设备上**所有**网桥的 IPv4 都不再经过 iptables（若设备还依赖网桥做热点访问控制，会一并放开）。测试环境可接受。

### 方案二（必须保留 br_netfilter 时）：加定向放行规则

桥接流量在 br_netfilter 下进入 FORWARD 链时，`-i` / `-o` 对应的是**物理以太口**（不是 `br0`），因此不要写 `-i br0 -o br0`（匹配不到任何包）。

最稳妥的是按网段放行（与接口名无关）：

```bash
adb shell "iptables -I FORWARD 1 -s 192.168.1.0/24 -d 192.168.1.0/24 -j ACCEPT"
```

如需再加按物理口的双向规则（`<ethA>` / `<ethB>` 以 `bridge link show` 输出为准）：

```bash
adb shell "iptables -I FORWARD 1 -i <ethA> -o <ethB> -j ACCEPT"
adb shell "iptables -I FORWARD 1 -i <ethB> -o <ethA> -j ACCEPT"
```

若使用 nftables，对应命令为：

```bash
adb shell "nft insert rule inet filter forward ip saddr 192.168.1.0/24 ip daddr 192.168.1.0/24 accept"
```

若两个以太口**不在同一 bridge**、而是两个独立接口靠 IP 转发：

```bash
adb shell "sysctl -w net.ipv4.ip_forward=1"
adb shell "iptables -I FORWARD 1 -i <ethA> -o <ethB> -j ACCEPT"
adb shell "iptables -I FORWARD 2 -i <ethB> -o <ethA> -j ACCEPT"
```

这种情况通常是 FORWARD 默认 DROP 导致，加 ACCEPT 即可，**不要加 NAT**。

### 方案三（若确认是 Android 以太网共享/热点引入的规则）

通过 `adb shell dumpsys ethernet` / `dumpsys tethering` 定位具体功能后，关闭该共享功能或对其规则做定向放行，并回报发现到的规则原文。

## 5. 改动后必须回报的内容

1. 三个 bridge-nf 参数的**改前 / 改后**值
2. `iptables -S` 的**改前 / 改后**完整输出（至少 FORWARD 链）
3. 实际执行过的命令原文
4. 完整回滚命令（例如 `echo 1 > /proc/sys/net/bridge/bridge-nf-call-iptables`；`iptables -D FORWARD ...`）
5. 是否已持久化。若未持久化，请明确标注"重启后失效"，**不要**擅自改写系统启动脚本

## 6. 验收标准（Jetson 侧验证）

改动完成后应满足：

1. `ping -c 10 192.168.1.10` → 0% 丢包
2. 向 `192.168.1.10:8891` 发单播 UDP 帧能收到 STM32 回复
3. `/usr/bin/catscope_stm32_ota --verify-only --fw-dir /usr/share/catscope/firmware/stm32/1.0.2` → 退出码 0
4. 不影响 RK3576 自身 `192.168.0.70` 的连通性（adb 与 WiFi 不断）

## 附：现场参考信息

- Jetson：`root@192.168.0.69`（WiFi，SSH 用），`enp1s0=192.168.1.1/24`（有线，接 RK3576）
- STM32：`192.168.1.10/24`，MAC `02:00:00:00:00:01`，UDP 8891（OTA 服务），串口 `/dev/ttyUSB0` 115200 8N1
- RK3576：`wlan0=192.168.0.70`，Android 14
