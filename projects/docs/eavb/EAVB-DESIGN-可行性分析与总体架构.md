# EAVB-DESIGN — eAVB 音频互联可行性分析与总体架构（RK3576 ↔ Jetson）

> 特征级架构设计：通过以太网 eAVB 实现 RK3576（Android 14）与 Jetson（Yocto/Linux）的双向音频，并为 RK3576 侧语音识别预留接入点。

| 项目 | 内容 |
|------|------|
| 文档版本 | v0.1 |
| 日期 | 2026-11-16 |
| 状态 | ✅ 权威（eAVB 跨板音频"怎么做"的唯一来源） |
| 目标板卡 | RK3576（IDO-EVB7608，Android 14）+ Jetson Nano B01/B02（Yocto/L4T） |
| 上级文档 | `../README.md`（RK3576 项目索引）；`yocto-jetson/docs/SWOAD/Audio-SFAD/`（Jetson 音频域权威） |
| 关联文档 | [EAVB-Jetson侧部署指南](EAVB-Jetson侧部署指南.md)、[EAVB-RK3576侧部署指南](EAVB-RK3576侧部署指南.md)、[EAVB-联调与验证指南](EAVB-联调与验证指南.md) |
| 图表语言 | 统一 PlantUML |
| 已确认决策 | ① 传输采用 IEEE 1722 AVTP/AF（AVnu libavtp），非 RTP/WebRTC（★D1）② 时钟采用 IEEE 802.1AS gPTP，GM 由 Jetson 担任（★D2）③ 下行音频 48kHz/16bit/2ch 立体声，上行音频 16kHz/16bit/1ch 单声道（★D3）④ RK3576 侧用 native NDK 服务（libavtp + AF_PACKET + AAudio），不复用 ALSA 插件（★D4）⑤ 三设备 L2 桥接局域网（RK3576 桥接两网口），不依赖 AVB 交换机（★D5） |

---

## 0. 目的与范围

### 0.1 目的

在 RK3576 与 Jetson 之间建立一条基于以太网的**确定性、低时延、可同步**的双向音频通道：

1. **下行（RK3576 → Jetson）**：RK3576 播放声音（TTS / 音效 / 提示音 / 文件），Jetson 的 ES8388 功放喇叭发声；
2. **上行（Jetson → RK3576）**：Jetson 板载麦克风（ES8388 ADC）录音，实时回传 RK3576；
3. **前向（RK3576 侧 ASR）**：上行音频最终输入 RK3576 的语音识别引擎（RK3576 6 TOPS NPU），实现"远端拾音 → 本地识别"。

### 0.2 术语

| 术语 | 全称 | 含义 |
|------|------|------|
| AVB | Audio Video Bridging | IEEE 802.1 确定性音视频传输标准族（TSN 前身） |
| gPTP | generalized PTP | IEEE 802.1AS，全网媒体时钟同步 |
| AVTP | Audio Video Transport Protocol | IEEE 1722，L2 音视频传输封装 |
| AAF | AVTP Audio Format | AVTP 的音频子格式（PCM 封装） |
| Talker | 发送方 | AVTP 流的生产者 |
| Listener | 接收方 | AVTP 流的消费者 |
| GM | Grandmaster | gPTP 时钟主节点 |
| MTT | Maximum Transit Time | 传输最大时延（AVTP 时间戳补偿） |

### 0.3 范围（分期）

| 内容 | 归属 |
|------|------|
| 网络拓扑（三设备桥接局域网）与物理层 | **[PLAN01](../architecture/PLAN01-RK3576-三设备局域网拓扑设计.md)（★D5）** |
| gPTP 时钟同步 | **本文档（★D2）** + Jetson/RK3576 部署指南 |
| AVTP 数据面（下行 + 上行两条流） | **本文档（音频参数契约 §4）** |
| Jetson 侧软件栈 | [EAVB-Jetson侧部署指南](EAVB-Jetson侧部署指南.md) |
| RK3576 侧软件栈（native 服务 + ASR 接入） | [EAVB-RK3576侧部署指南](EAVB-RK3576侧部署指南.md) |
| 联调与验证 | [EAVB-联调与验证指南](EAVB-联调与验证指南.md) |

---

## 1. 总体架构

```plantuml
@startuml EAVB-总体架构
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

package "RK3576（Android 14，Talker for 下行 / Listener for 上行）" {
    [TTS / 音效 / 文件\n（PCM 源）] as SRC
    [eavb_agent\nnative 服务\nlibavtp + AF_PACKET] as RK_AGENT
    [ASR 引擎\nRKNN / Sherpa-ONNX\n（6 TOPS NPU）] as ASR
    [AudioTrack / AAudio\n（可选本地回放）] as AT
    SRC -down-> RK_AGENT : PCM 喂入（下行源）
    RK_AGENT -up-> ASR : 上行 PCM（16k/16/1ch）
    RK_AGENT .right.> AT : 可选本地监听
}

package "Jetson（Yocto/Linux，Listener for 下行 / Talker for 上行）" {
    [aaf ALSA 插件\n（listener + talker）] as AAF
    [PipeWire + WirePlumber\n（混音 / 路由）] as PW
    [ES8388 Codec + NS4150B 功放\n（I2S，喇叭）] as CODEC
    [ES8388 ADC 麦克风\n（板载模拟 MIC）] as MIC
    AAF -down-> PW : 下行 node（48k/16/2ch）
    PW -down-> CODEC : 本地混音 → 喇叭
    MIC -up-> PW : 录音路径
    PW -up-> AAF : 上行 node（16k/16/1ch）
}

package "时钟域（gPTP，802.1AS）" {
    [ptp4l（GM）\nJetson] as GM
    [ptp4l（slave）\nRK3576] as SLAVE
}

network "以太网（点对点直连 / AVB 交换机）" as ETH

RK_AGENT -right-> ETH : 下行 AVTP 流 A（EtherType 0x22F0）
ETH -down-> AAF
AAF -left-> ETH : 上行 AVTP 流 B（EtherType 0x22F0）
ETH -left-> RK_AGENT
GM .. ETH : gPTP 报文
SLAVE .. ETH : gPTP 报文

@enduml
```

**数据面两条独立 AVTP 流**：

| 流 | 方向 | Talker | Listener | 内容 | 音频参数 |
|----|------|--------|----------|------|---------|
| 流 A（下行） | RK3576 → Jetson | RK3576 | Jetson | TTS/音效/文件播放 | 48kHz / 16bit / 2ch |
| 流 B（上行） | Jetson → RK3576 | Jetson | RK3576 | 麦克风录音 | 16kHz / 16bit / 1ch |

> 两条流互为独立的 Talker/Listener 对，各自拥有独立的 64-bit stream_id，可同时全双工运行（与 Jetson 本地 I2S 的全双工约束无关——AVTP 走以太网，不占用 I2S 分时）。

---

## 2. 技术选型

### 2.1 传输协议对比

| 方案 | 时钟同步 | 时延 | Android 支持 | 结论 |
|------|---------|------|-------------|------|
| **IEEE 1722 AVTP/AF（eAVB）** | gPTP 媒体时钟 | 确定性、低抖动（<2ms 可调） | 需自研 native 层 | ✅ **选定（★D1）** |
| RTP/UDP（Live555/GStreamer） | NTP/PTP 可选 | 抖动大、需大 jitter buffer | 较好 | 备选（验证用） |
| WebRTC（Audio） | NTP/SRTP | 100ms+ 级 | 依赖完整 WebRTC 栈 | 过重 |
| PulseAudio RTP / JACK net | 弱 | 抖动大 | 无 Android Pulse | 不适合 |
| 纯 TCP/自定义 | 无 | 不可控 | 自研 | 仅调试 |

**选定理由（★D1）**：eAVB 提供**媒体时钟同步 + 确定性时延**，是"RK3576 播放 / Jetson 录音"这类对同步与低时延有要求的场景的正确选择；且 libavtp 是轻量 C 库，可在 RK3576 用 NDK 交叉编译。RTP/UDP 保留作为**首期链路连通性验证的过渡手段**（先证明 PCM 能在两端互通，再切换到 AVTP 以获得确定性时延）。

### 2.2 时钟同步方案（★D2）

- 采用 **IEEE 802.1AS gPTP**，Linux 实现为 `linuxptp`（`ptp4l`）。
- **GM（Grandmaster）由 Jetson 担任**，RK3576 为 slave。理由：
  1. Jetson 为标准 Yocto/Linux，`ptp4l` 直接可用；
  2. RK3576 Android 侧跑 gPTP 需要额外移植（内核 PTP 时钟 + 硬件时间戳使能），先当 slave 降低首期风险；
  3. GM 只需"发时间"，slave 需要"跟时间"，把复杂一侧放在 Linux 侧更稳妥。
- **硬件时间戳**优先（`stmmac`/`eqos` 驱动均支持 PTP）；若 RK3576 Android 内核未使能 `CONFIG_PTP_1588_CLOCK`，首期用**软件时间戳**降级（音频对 ±100µs 级抖动容忍度高，点对点直连下足够）。

### 2.3 双侧软件栈

| 层 | Jetson（Linux） | RK3576（Android） |
|----|----------------|-------------------|
| 时钟 | `linuxptp`/`ptp4l`（GM） | `ptp4l`（slave，NDK 移植） |
| AVTP 库 | `libavtp` | `libavtp`（NDK 交叉编译） |
| 音频接入 | `aaf` ALSA 插件 → PipeWire → ES8388 | `eavb_agent` native 服务 → AAudio/AudioTrack/AudioRecord |
| 以太网 | AF_PACKET（EtherType 0x22F0） | AF_PACKET（EtherType 0x22F0，需 root/CAP_NET_RAW） |

**关键不对称性（★D4）**：Jetson 侧可直接用 AVnu 提供的 `aaf` ALSA 插件（libavtp 自带），无缝融入现有 PipeWire/ALSA 栈；**RK3576 Android 侧没有标准 ALSA-lib 插件机制**，因此必须写一个 native NDK 服务 `eavb_agent`，用 libavtp 自己封装/解析 AVTP 帧，通过 AF_PACKET 收发，音频侧走 Android 原生 AAudio/AudioRecord/AudioTrack。

---

## 3. AVTP 数据面契约

### 3.1 帧封装（L2）

| 字段 | 值 | 说明 |
|------|----|------|
| EtherType | `0x22F0` | AVTP |
| 目的 MAC | 点对点：对端单播 MAC；组播：AVB 保留组播 | 首期用单播（★D5） |
| VLAN/优先级 | 可选（802.1Q PCP，SR Class A=3 / B=2） | 直连可不带；过交换机需 CBS |

### 3.2 AAF PDU 关键字段（数据结构契约）

> 仅列数据面需要理解的字段；完整定义与编解码以 libavtp `avtp_aaf_pdu_*` API 为准。

| 字段 | 位宽 | 含义 |
|------|------|------|
| subtype | 8bit | `0x02` = AAF |
| sv（stream_id valid） | 1bit | 置 1 时 stream_id 有效 |
| version | 3bit | AVTP 版本（0） |
| stream_id | 64bit | 全局唯一流标识（两条流各一） |
| avtp_timestamp | 32bit | 首个采样点的呈现时间（gPTP 时域，`采样时刻 + MTT`） |
| format | 8bit | 采样格式（AF_PCM/S16_LE） |
| channels | 8bit | 声道数 |
| depth | 8bit | 位深（16） |
| stream_data_len | 16bit | 本 PDU 数据长度（字节） |
| seq_num | 8bit | 递增序号（丢包/乱序检测） |
| timestamp_uncertain | 1bit | 时间戳不确定标记 |
| 数据 | N×ch×depth/8 | 交织 PCM（每 PDU 采样数 = frames_per_pdu） |

### 3.3 Talker / Listener 行为

| 角色 | 职责 |
|------|------|
| Talker | 每 `frames_per_pdu` 个采样打包一帧：填 stream_id、递增 seq_num、写 avtp_timestamp = 当前 gPTP 时间 + MTT，发送 |
| Listener | 校验 stream_id、按 seq_num 检测连续性、按 avtp_timestamp 缓冲到呈现时刻后交给上层（Playback 或 ASR） |

---

## 4. 音频参数契约（★D3）

| 项 | 流 A（下行：RK3576→Jetson） | 流 B（上行：Jetson→RK3576） |
|----|---------------------------|---------------------------|
| 采样率 | 48000 Hz | 16000 Hz |
| 位深 | 16 bit（S16_LE） | 16 bit（S16_LE） |
| 声道 | 2（立体声，匹配 ES8388） | 1（单声道，匹配板载 MIC + ASR） |
| 码率 | 1536 kbps | 256 kbps |
| frames_per_pdu | 6（1 PDU = 125µs @48k，Class A 节奏） | 6（375µs @16k） |
| stream_id | 独立分配（如 `..:0001`） | 独立分配（如 `..:0002`） |

> **为什么上行用 16k/16/1ch**：主流嵌入式 ASR（Whisper/Sherpa-ONNX/Paraformer/RKLLM）的标准输入即为 **16kHz 单声道 16-bit PCM**。上行直接以 ASR 参数传输，省去 RK3576 侧重采样，录音→识别零转码。若未来需要更高保真录音，再增加一路 48k 流，与 ASR 流并存。

---

## 5. ASR 前向兼容设计

RK3576 的 6 TOPS NPU 承担语音识别，`eavb_agent` 的上行输出即为 ASR 输入：

```
Jetson MIC → AVTP 流 B → eavb_agent(listener) → PCM ring buffer → ASR 前端(VAD) → 识别引擎(RKNN/ONNX) → 文本
```

设计约束（后续实现时落地，本文档只契约接口）：

| 约束 | 说明 |
|------|------|
| 采样格式 | 16kHz/16bit/1ch 直连，ASR 无需重采样（★D3） |
| VAD | 在 `eavb_agent` 与 ASR 之间加 VAD（语音端点检测），静音不送识别 |
| 数据接口 | `eavb_agent` 以回调/PCM 环形缓冲对外输出，不耦合具体 ASR 引擎 |
| 引擎选型 | 候选：Sherpa-ONNX（RKNN/CPU）、Whisper（RKLLM/onnxruntime）、FunASR/Paraformer（rknn）；以 RKNN 工具链对 NPU 的利用率与模型精度评估后定 |

---

## 6. 关键决策记录

| 编号 | 决策 | 理由 |
|------|------|------|
| ★D1 | 传输用 IEEE 1722 AVTP/AF | 媒体时钟同步 + 确定性时延；libavtp 可 NDK 交叉编译 |
| ★D2 | gPTP GM 由 Jetson 担任 | Linux 侧 ptp4l 就绪，降低 Android 侧首期风险 |
| ★D3 | 下行 48k/16/2ch，上行 16k/16/1ch | 下行匹配 ES8388 立体声；上行匹配 ASR 标准输入 |
| ★D4 | RK3576 用 native 服务，不用 ALSA 插件 | Android 无标准 ALSA 插件机制 |
| ★D5 | 三设备 L2 桥接局域网（RK3576 br0 桥接两网口），不依赖 AVB 交换机 | 见 [PLAN01](../architecture/PLAN01-RK3576-三设备局域网拓扑设计.md)；保持既有 STM32↔Jetson 业务 + 支持 eAVB |

---

## 7. 分期计划

| 阶段 | 内容 | 验收判据 |
|------|------|---------|
| P0 | 网络连通 + RTP/UDP 过渡验证 | 两端裸 PCM 可互发，`tcpdump` 见 EtherType |
| P1 | gPTP 同步（Jetson=GM，RK3576=slave） | `ptp4l` slave 进入 SLAVE 状态，offset < 1µs（或软时间戳 <100µs） |
| P2 | 下行流 A（RK3576→Jetson 播放） | RK3576 发声，Jetson 喇叭出声，无明显爆音 |
| P3 | 上行流 B（Jetson→RK3576 录音） | Jetson MIC 拾音，RK3576 侧 PCM/文件正确 |
| P4 | 全双工 + ASR 接入 | 双向同时工作；上行 PCM 送入 ASR 出文本 |

---

## 8. 风险与对策

| 风险 | 影响 | 对策 |
|------|------|------|
| RK3576 Android 内核未使能 PTP 硬件时间戳 | gPTP 精度下降 | 首期软件时间戳降级；必要时回编译内核开 `CONFIG_PTP_1588_CLOCK` |
| RK3576 native 服务需 root / CAP_NET_RAW 收发 AF_PACKET | 部署受限 | userdebug 下 root 运行，或设 SELinux 域/能力 |
| 帧丢失 / 乱序导致爆音 | 音质 | 首期直连丢包率≈0；保留 jitter buffer（MTT）与 seq_num 检测 |
| 上行 16k 采样不满足高保真录音需求 | 音质 | 未来加一路 48k 流并存（§4 备注） |
| AVB 交换机缺失时 QoS 无保障 | 时延抖动 | 首期点对点无竞争流量，无需 CBS；多流量场景再上交换机 |

---

## 9. 参考链接

- libavtp（AVnu）：https://github.com/AVnu/libavtp
- linuxptp：https://github.com/richardcochran/linuxptp 或发行版包
- IEEE 1722-2016 / IEEE 802.1AS-2020：以标准原文为准
- Jetson 音频域：`yocto-jetson/docs/SWOAD/Audio-SFAD/Audio-SFAD.md`
