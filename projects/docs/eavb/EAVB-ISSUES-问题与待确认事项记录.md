# EAVB-ISSUES — eAVB 跨板音频 问题与待确认事项记录

> 记录 eAVB 方案（RK3576 ↔ Jetson）在进入执行前**需确认 / 待决策 / 已识别风险**的清单。
> 作为 P0 执行前的待办基线，逐项关闭后打勾。

| 项目 | 内容 |
|------|------|
| 文档版本 | v0.1 |
| 日期 | 2026-11-16 |
| 状态 | ✅ 记录（执行前待办基线） |
| 上级文档 | [EAVB-DESIGN-可行性分析与总体架构](EAVB-DESIGN-可行性分析与总体架构.md) |

---

## 1. 待确认事项（阻塞执行）

| 编号 | 问题 | 影响 | 现状 | 优先级 | 建议 / 待确认 |
|------|------|------|------|--------|--------------|
| Q1 | RK3576 Android 内核是否使能 gPTP 硬件时间戳（`CONFIG_PTP_1588_CLOCK` / stmmac PTP） | 决定 gPTP 精度：硬件时间戳 <1µs vs 软件时间戳 <100µs；影响是否需要回编译 RK3576 内核 | 未确认 | **高** | 先 `adb shell ls /sys/class/ptp/` 验证；无则首期软件时间戳降级跑通，再评估是否回编译内核 |
| Q2 | 网络拓扑：三设备如何组网（RK3576 两网口） | 影响 eAVB 数据面与既有 STM32↔Jetson 业务 | ✅ 已确定 | 高 | RK3576 L2 桥接（br0），见 [PLAN01](../architecture/PLAN01-RK3576-三设备局域网拓扑设计.md) |
| Q3 | RK3576 以太网口（GbE）是否已启用、驱动是否为 stmmac 系（含 PTP 支持） | 决定 AVTP 收发路径与 PTP 能力 | 未确认 | 高 | 板端 `ip link` / `dmesg | grep -iE "stmmac|gmac|eth"` 核对 |
| Q4 | RK3576 下行播放的 PCM 源具体是什么（TTS / 音效 / 文件 / 本地录音） | 决定 `eavb_agent` Talker 侧的取数接口 | 未确认 | 中 | 明确是 TTS 引擎输出还是固定音效/WAV，据此定 JNI 取数路径 |
| Q5 | 网段 / IP / MAC 规划 | 决定静态 IP 与 Talker 目的 MAC | ✅ IP 已确定，MAC 待记录 | 中 | 见 [PLAN01](../architecture/PLAN01-RK3576-三设备局域网拓扑设计.md)：Jetson `.1` / RK3576 `.2` / STM32 `.10`（`192.168.1.0/24`） |
| Q6 | RK3576 板是否具备 mini PCIe 插槽 / USB2.0 引出 / SIM 座 / 3.3V 供电 / 天线接口 | 决定 RG200U-CN modem 能否物理接入 | 未确认 | 高 | 核对 IDO-EVB7608 硬件（见 [PLAN02](../architecture/PLAN02-RK3576-4G5G-WAN网关设计.md) §8） |
| Q7 | Android 侧拨号方式：RIL 集成 vs 用户态 QMI/ECM | 决定上网稳定性与系统路由管理，手搓默认路由可能冲突 netd | 未确认 | 高 | 优先 RIL 集成（★M3，见 PLAN02） |

## 2. 待决策事项

| 编号 | 决策点 | 候选 | 现状 | 建议 |
|------|--------|------|------|------|
| D1 | ASR 引擎选型 | Sherpa-ONNX（RKNN/CPU）/ Whisper（RKLLM/onnxruntime）/ FunASR-Paraformer（RKNN） | 未定 | 以 RKNN 对 6 TOPS NPU 利用率 + 中文流式能力评估后定 |
| D2 | 上行录音是否需要额外 48kHz 高保真流 | 单条 16k 流（ASR 专用）/ 双流（16k ASR + 48k 录音）并存 | 未定 | 首期只做 16k 流（★D3），保真需求出现再加 48k |
| D3 | RK3576 native 服务权限方案 | root 运行 / SELinux 定制域 + CAP_NET_RAW | 未定 | userdebug 首期 root 运行，量产再收敛 SELinux |

## 3. 已识别风险（对策见 DESIGN §8）

| 编号 | 风险 | 缓解 |
|------|------|------|
| R1 | RK3576 内核无 PTP 硬件时间戳 | 软件时间戳降级（Q1） |
| R2 | AF_PACKET 权限 / SELinux 拦截 | root 运行 / 放行（D3） |
| R3 | 帧丢失 / 乱序致爆音 | MTT jitter buffer + seq_num 检测 |
| R4 | 上行 16k 不满足高保真录音 | 未来加 48k 双流（D2） |
| R5 | modem 供电/天线/散热不良致掉线 | 独立 3.3V、双天线、散热（PLAN02 §8） |

---

## 4. 变更记录

| 日期 | 版本 | 变更 |
|------|------|------|
| 2026-11-16 | v0.1 | 初始记录：Q1–Q5、D1–D3、R1–R4 |
