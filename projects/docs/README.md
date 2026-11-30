# RK3576 项目文档索引

> 本索引统一维护 RK3576（IDO-EVB7608）与 Jetson（CatFinder）双侧的跨板开发文档。
> 根目录下保留了 RK3576 侧的环境/编译/烧录指南（平铺文件），本文档目录 `docs/` 按主题分目录组织，
> 目录与命名规范对齐 [`yocto-jetson/docs/`](../../Android14/yocto-jetson/docs/) 的风格（PLAN/DOC/GUIDE/SFAD 前缀）。

---

## 目录结构总览

```
yocto-rk3576/
├── docs/                                    # 本文档目录（按主题组织）
│   ├── README.md                            # 本文档（索引入口）
│   ├── architecture/                        # 组网拓扑 / WAN 上网 / 远程桌面（RK3576 + Jetson + STM32）
│   │   ├── PLAN01-RK3576-三设备局域网拓扑设计.md
│   │   ├── PLAN02-RK3576-4G5G-WAN网关设计.md
│   │   ├── PLAN03-RK3576-无显示5G远程桌面设计.md
│   │   ├── PLAN04-RK3576-自研远程安卓桌面APP可行性分析.md
│   │   └── PLAN05-RK3576-自研远程桌面软件架构与开发计划.md
│   ├── rk3576/                              # RK3576 侧环境 / 编译 / 烧录指南
│   │   ├── DOC-RK3576-Android软件架构.md
│   │   ├── GUIDE01-RK3576-Yocto开发环境搭建指南.md
│   │   ├── GUIDE02-RK3576-Android开发环境搭建指南.md
│   │   ├── GUIDE03-RK3576-Android14-Docker编译指南.md
│   │   ├── GUIDE04-RK3576-镜像烧录指南.md
│   │   ├── GUIDE05-RK3576-RK1828部署Qwen3-8B大模型.md
│   │   ├── GUIDE06-RK3576-Android镜像烧录指南.md
│   │   └── GUIDE07-RK1828-RK3576大模型算子优化指南.md
│   └── eavb/                                # eAVB 音频互联（RK3576 ↔ Jetson）
│       ├── EAVB-DESIGN-可行性分析与总体架构.md
│       ├── EAVB-Jetson侧部署指南.md
│       ├── EAVB-RK3576侧部署指南.md
│       ├── EAVB-联调与验证指南.md
│       └── EAVB-ISSUES-问题与待确认事项记录.md
```

---

## 〇、architecture/ — 三设备局域网拓扑（RK3576 + Jetson + STM32）

> RK3576 以两网口桥接既有 Jetson↔STM32 网络，保持既有业务 + 支持 eAVB。

| 文档 | 角色 | 状态 |
|------|------|------|
| [PLAN01-RK3576-三设备局域网拓扑设计](architecture/PLAN01-RK3576-三设备局域网拓扑设计.md) | 组网方案（L2 桥接 br0 / IP 规划 / eAVB 落点） | ✅ 权威 |
| [PLAN02-RK3576-4G5G-WAN网关设计](architecture/PLAN02-RK3576-4G5G-WAN网关设计.md) | RG200U-CN 上网接入 / wwan0 WAN / NAT 网关 | ✅ 权威 |
| [PLAN03-RK3576-无显示5G远程桌面设计](architecture/PLAN03-RK3576-无显示5G远程桌面设计.md) | 无物理显示 + 5G 远程控制（scrcpy 虚拟显示 + Tailscale 组网） | ✅ 权威 |
| [PLAN04-RK3576-自研远程安卓桌面APP可行性分析](architecture/PLAN04-RK3576-自研远程安卓桌面APP可行性分析.md) | 自研远程桌面 APP 可行性、方案对比、M0 验证结论 | ✅ 权威 |
| [PLAN05-RK3576-自研远程桌面软件架构与开发计划](architecture/PLAN05-RK3576-自研远程桌面软件架构与开发计划.md) | 架构设计 + CP0~CP8 检查点 + WP1~WP12 开发计划 | ✅ 权威 |
| [PLAN04-RK3576-自研远程安卓桌面APP可行性分析](architecture/PLAN04-RK3576-自研远程安卓桌面APP可行性分析.md) | 自研远程安卓桌面 APP 的可行性论证与架构选型（fork scrcpy + 自研控制端） | 📋 待评审 |

---

## 一、eavb/ — eAVB 音频互联（RK3576 ↔ Jetson）

> 目标：通过以太网 eAVB（IEEE 802.1AS gPTP + IEEE 1722 AVTP/AF）实现两块板卡的双向音频——
> **RK3576 播放声音到 Jetson（下行）**、**Jetson 录音回传 RK3576（上行）**，并为 RK3576 侧语音识别（ASR）预留接入点。

| 文档 | 角色 | 状态 |
|------|------|------|
| [EAVB-DESIGN-可行性分析与总体架构](eavb/EAVB-DESIGN-可行性分析与总体架构.md) | 总体架构、技术选型、音频参数契约、时钟同步方案、分期计划（单一权威） | ✅ 权威 |
| [EAVB-Jetson侧部署指南](eavb/EAVB-Jetson侧部署指南.md) | Jetson（Yocto/Linux）侧 gPTP + libavtp/aaf ALSA 插件 + PipeWire 部署 | ✅ 指南 |
| [EAVB-RK3576侧部署指南](eavb/EAVB-RK3576侧部署指南.md) | RK3576（Android 14）侧 native 服务 + libavtp + AF_PACKET + AAudio/ASR 接入 | ✅ 指南 |
| [EAVB-联调与验证指南](eavb/EAVB-联调与验证指南.md) | 分阶段联调、时延/质量验证、排障表 | ✅ 指南 |
| [EAVB-ISSUES-问题与待确认事项记录](eavb/EAVB-ISSUES-问题与待确认事项记录.md) | 执行前待确认/待决策/风险清单（Q1–Q7、D1–D3、R1–R5） | ✅ 记录 |

---

## 二、rk3576/ — RK3576 侧软件架构 / 环境 / 编译 / 烧录

| 文档 | 角色 |
|------|------|
| [DOC-RK3576-Android软件架构](rk3576/DOC-RK3576-Android软件架构.md) | RK3576 基于 Android 14 的软件架构（参考 Jetson，单一权威） |
| [GUIDE01-RK3576-Yocto开发环境搭建指南](rk3576/GUIDE01-RK3576-Yocto开发环境搭建指南.md) | Linux/Yocto 侧环境 |
| [GUIDE02-RK3576-Android开发环境搭建指南](rk3576/GUIDE02-RK3576-Android开发环境搭建指南.md) | Android SDK 获取与编译（外部编译机） |
| [GUIDE03-RK3576-Android14-Docker编译指南](rk3576/GUIDE03-RK3576-Android14-Docker编译指南.md) | Android14 Docker 编译环境（WSL2） |
| [GUIDE04-RK3576-镜像烧录指南](rk3576/GUIDE04-RK3576-镜像烧录指南.md) | Linux/Yocto 整包烧录与分区烧写 |
| [GUIDE05-RK3576-RK1828部署Qwen3-8B大模型](rk3576/GUIDE05-RK3576-RK1828部署Qwen3-8B大模型.md) | RK1828 M.2 算力卡上部署 Qwen3-8B（RKNN3 SDK） |
| [GUIDE06-RK3576-Android镜像烧录指南](rk3576/GUIDE06-RK3576-Android镜像烧录指南.md) | Android 14 镜像烧录（GPT 动态分区） |
| [GUIDE07-RK1828-RK3576大模型算子优化指南](rk3576/GUIDE07-RK1828-RK3576大模型算子优化指南.md) | RK1828+RK3576 大模型算子/内存/传输/调度全栈优化 |
| [PLAN06-RK3576-RK1828算力卡部署计划-V1.1.0](rk3576/PLAN06-RK3576-RK1828算力卡部署计划-V1.1.0.md) | 基于 RK182X M.2 SDK V1.1.0 的部署计划：供电/散热 → PCIe → 驱动 3.3.1 → 固件 1.1.0 → 模型与产品化 |
| [GUIDE10-RK3576-RG200U-CN模块BringUp指南](rk3576/GUIDE10-RK3576-RG200U-CN模块BringUp指南.md) | RG200U-CN Mini PCIe（USB）在 Android 14 上的数据卡模式 bring up（`usb0` + EthernetService） |
| [GUIDE11-RK3576-RG200U-CN测试指南与展锐高通5G差异](rk3576/GUIDE11-RK3576-RG200U-CN测试指南与展锐高通5G差异.md) | RG200U-CN 六级验收测试方法，以及展锐/高通 5G 平台与 Android 接入差异 |
| [GUIDE12-RK3576-scrcpy虚拟显示验证-Windows侧交接](rk3576/GUIDE12-RK3576-scrcpy虚拟显示验证-Windows侧交接.md) | M0 剩余验证：scrcpy 3.x `--new-display` 虚拟显示 + UHID 注入端到端（Windows 侧 adb 执行） |

---

## 文档快速导航（按开发阶段）

| 阶段 | 推荐阅读 |
|------|---------|
| **了解 RK3576 软件架构** | `rk3576/DOC-RK3576-Android软件架构` |
| **了解 eAVB 整体方案** | `eavb/EAVB-DESIGN-可行性分析与总体架构` |
| **Jetson 侧部署** | `eavb/EAVB-Jetson侧部署指南` |
| **RK3576 侧部署** | `eavb/EAVB-RK3576侧部署指南` |
| **两端联调** | `eavb/EAVB-联调与验证指南` |
| **RK3576 编译环境** | `rk3576/GUIDE03-RK3576-Android14-Docker编译指南` |
| **RK3576 烧录** | `rk3576/GUIDE04`（Linux） / `rk3576/GUIDE06`（Android） |
| **RK1828 算力卡部署** | `rk3576/PLAN06-RK3576-RK1828算力卡部署计划-V1.1.0` |

---

## 相关外部基线（Jetson 侧，引用不复制）

> Jetson（CatFinder）音频域权威设计位于 `yocto-jetson/docs/SWOAD/Audio-SFAD/`，其中已确定：
> codec 为 **ES8388（双 DAC 立体声）**、Sound server 为 **PipeWire + WirePlumber**、I2S 主时钟 256×fs。
> eAVB 的 Jetson 侧只是在这套已有音频栈之上增加一条 AVTP 网络端点，不改变本地 I2S/混音架构。

- [Audio-SFAD（Jetson 音频域权威）](../../Android14/yocto-jetson/docs/SWOAD/Audio-SFAD/Audio-SFAD.md)
- [ES8311 → ES8388 Codec Bring-up（历史参考）](../../Android14/yocto-jetson/docs/SWOAD/Audio-SFAD/ES8311-Codec-Jetson-Nano-Bring-Up-And-Debug-Guide.md)
