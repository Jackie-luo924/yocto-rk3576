# PLAN02 — RK3576 4G/5G 上网接入与网关设计（RG200U-CN）

> 在 PLAN01 三设备局域网基础上，给 RK3576 插 RG200U-CN mini PCIe modem 实现上网，评估架构影响并把 modem 纳入设计。

| 项目 | 内容 |
|------|------|
| 文档版本 | v0.1 |
| 日期 | 2026-11-16 |
| 状态 | ✅ 权威（RK3576 WAN 上网接入方案唯一来源） |
| 目标板卡 | RK3576（IDO-EVB7608）+ Quectel RG200U-CN（mini PCIe，5G NR） |
| 上级文档 | [PLAN01](PLAN01-RK3576-三设备局域网拓扑设计.md)（LAN 拓扑）、[`../README.md`](../README.md) |
| 关联文档 | [EAVB-DESIGN](../eavb/EAVB-DESIGN-可行性分析与总体架构.md)、[EAVB-ISSUES](../eavb/EAVB-ISSUES-问题与待确认事项记录.md) |
| 图表语言 | 统一 PlantUML |

---

## 0. 目的

RK3576 通过 RG200U-CN modem 接入 5G/LTE 实现上网。评估其对 PLAN01 三设备局域网（br0 桥接 + eAVB）的影响，并明确 RK3576 的新角色与 WAN 数据面。

---

## 1. RG200U-CN 接口与形态

| 项 | 值 |
|----|----|
| 模块 | Quectel RG200U-CN（5G NR Sub-6GHz，兼容 LTE） |
| 形态 | **Mini PCIe** |
| 数据接口 | **USB 2.0**（Mini PCIe 引脚上的 USB 差分对） |
| 供电 | 3.3V（Mini PCIe 标准供电） |
| 外设依赖 | **SIM 卡座 + 主/分集天线** |
| 系统侧枚举 | Linux/Android 上为 USB 设备；经 RIL(QMI/RMNET) 或 QMI/MBIM/ECM/PPP 建立 `wwan0` |

> 关键：modem 走 **USB**，与 eth0/eth1（GMAC）完全独立，不占用网络 MAC。

---

## 2. 拓扑（三设备 LAN + modem WAN）

```
                运营商 5G/LTE 空口
                        │
                 RG200U-CN (mini PCIe)
                        │ USB 2.0
        ┌───────────────▼───────────────┐
        │            RK3576             │
        │  wwan0 (WAN, 运营商分配)       │──► 上网 / 云端
        │  br0 = eth0 + eth1 (LAN 192.168.1.0/24) │
        │  （L2 桥接 + eAVB 端点 + 网关） │
        └──────────┬────────────┬───────┘
              eth0 │            │ eth1
          ┌────────▼───┐   ┌────▼───────┐
          │   Jetson   │   │   STM32    │
          │  .1 (LAN)  │   │  .10 (LAN) │
          └────────────┘   └────────────┘
```

```plantuml
@startuml RK3576-WAN
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

cloud "运营商 5G/LTE" as NET
component "RG200U-CN\nmini PCIe / USB2.0" as MDM
component "RK3576" as R
component "Jetson\n192.168.1.1" as J
component "STM32\n192.168.1.10" as S

NET <--> MDM : 空口
MDM <--> R : USB → wwan0 (WAN)
R <--> J : eth0（br0，eAVB + 既有 UDP）
R <--> S : eth1（br0，既有 UDP）
@enduml
```

---

## 3. 对现有架构的影响

| 维度 | 变化 | 说明 |
|------|------|------|
| 接口数量 | 2 → 3 | 新增 `wwan0`（L3 WAN），与 `br0`（L2 LAN）并列 |
| RK3576 角色 | 桥接节点 → **网关 + 桥接 + eAVB 端点 + WAN 接入** | 承担 NAT / 路由 |
| LAN（br0） | **不变** | eth0+eth1 仍 L2 桥接，STM32↔Jetson 业务照旧 |
| eAVB | **不受影响** | AVTP 是 L2，只在 br0 内；gPTP 也不经过 wwan0 |
| 路由 | 新增默认路由 | 本地 `192.168.1.0/24` 走 br0；互联网走 wwan0（Android ConnectivityService/netd 管理） |
| 带宽 | 新增 WAN 上行 | 不影响 LAN 内部 eAVB（音频不经过 wwan0） |

**关键约束**：`wwan0` **绝不能加入 br0**。modem 是 L3 WAN，加入桥会把 4G 网络侧的二层流量与 LAN 混在一起。

---

## 4. IP 规划补充

| 接口 | 网段 | IP | 来源 |
|------|------|----|------|
| br0（LAN） | 192.168.1.0/24 | 192.168.1.2（LAN 网关） | 静态 |
| wwan0（WAN） | 运营商分配 | 动态 / APN | 运营商 DHCP 或 RIL 下发 |
| Jetson | 192.168.1.0/24 | 192.168.1.1 | 静态（不变） |
| STM32 | 192.168.1.0/24 | 192.168.1.10 | 静态（不变） |

---

## 5. 网关与 NAT 设计

### 5.1 决策点：上网范围（★M1）

| 选项 | 说明 | 改动 |
|------|------|------|
| **A. 仅 RK3576 上网**（推荐首期） | wwan0 只服务 RK3576 本地（模型下载/OTA/系统更新） | LAN 零改动 |
| B. NAT 供全 LAN 上网 | RK3576 做 NAT，让 Jetson/STM32 也经 4G 上网 | Jetson/STM32 加默认路由 + RK3576 NAT |

### 5.2 NAT 实现（选项 B，Android 侧 root）

```bash
# 开启转发
echo 1 > /proc/sys/net/ipv4/ip_forward
# LAN → WAN 源地址转换
iptables -t nat -A POSTROUTING -o wwan0 -j MASQUERADE
iptables -A FORWARD -i br0 -o wwan0 -j ACCEPT
iptables -A FORWARD -i wwan0 -o br0 -m state --state ESTABLISHED,RELATED -j ACCEPT
```

- Jetson：`ip route add default via 192.168.1.2`
- STM32：lwIP 设默认网关 `192.168.1.2`（仅当 STM32 需要外网时）

> 注意：Android 的默认路由由 **ConnectivityService + netd** 按网络策略管理。建议优先走 **RIL 集成**让系统自动管理蜂窝数据；若用户态 QMI 手搓默认路由，可能与 netd 的 fwmark/多网络路由策略冲突（见 ISSUES Q7）。

---

## 6. eAVB 不受影响说明

- eAVB 的两条 AVTP 流 + gPTP 全部限定在 **br0（LAN）** 内，属 L2；
- modem 的 `wwan0` 是独立 L3 WAN，不进入桥、不参与 gPTP、不承载 AVTP；
- 因此新增 modem **对 eAVB 的时钟同步、时延、数据面均无影响**。
- 前向注意：若未来把 ASR 改为**云端识别**（音频经 4G 上传），则时延/带宽由 wwan0 决定，与当前"RK3576 本地 NPU 识别"假设不同——当前设计仍以本地识别为准（见 [EAVB-DESIGN §5](../eavb/EAVB-DESIGN-可行性分析与总体架构.md)）。

---

## 7. 决策记录

| 编号 | 决策 | 理由 |
|------|------|------|
| ★M1 | 首期仅 RK3576 自身上网（NAT 全 LAN 为可选扩展） | 需求最小化，LAN 零改动 |
| ★M2 | wwan0 作为独立 WAN，不并入 br0 | 避免 4G 二层流量污染 LAN |
| ★M3 | 蜂窝数据优先走 Android RIL/ConnectivityService | 与系统路由/DNS 策略一致，避免手搓路由冲突 |

---

## 8. 待确认 / 风险

| 编号 | 项 | 影响 | 对策 |
|------|----|------|------|
| Q6 | RK3576 板是否有 mini PCIe 插槽 / USB 2.0 引出、SIM 座、3.3V 供电、天线接口 | 决定 modem 能否物理接入 | 核对 IDO-EVB7608 硬件（见 ISSUES） |
| Q7 | Android 侧拨号方式：RIL 集成 vs 用户态 QMI/ECM | 决定上网稳定性与路由管理 | 优先 RIL；见 ISSUES |
| R5 | modem 供电不稳 / 天线差 / 散热导致掉线 | 上网中断 | 独立 3.3V、双天线、散热 |

---

## 9. 参考

- 局域网拓扑：[PLAN01](PLAN01-RK3576-三设备局域网拓扑设计.md)
- eAVB：[EAVB-DESIGN](../eavb/EAVB-DESIGN-可行性分析与总体架构.md)
- 待确认清单：[EAVB-ISSUES](../eavb/EAVB-ISSUES-问题与待确认事项记录.md)
