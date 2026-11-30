# DOC-RK3576-Android软件架构 — RK3576 基于 Android 14 的软件架构（参考 Jetson）

> 从 RK3576（Android 14）视角提炼的软件架构，并以 Jetson（Yocto/Linux）为对照基线。
> 核心结论：两侧音频硬件同源（均 ES8388），差异集中在软件接入层——Jetson 复用 `aaf` ALSA 插件，
> RK3576 因 Android 无标准 ALSA 插件机制，必须自研 native 服务 `eavb_agent`。

| 项目 | 内容 |
|------|------|
| 文档版本 | v1.1 |
| 日期 | 2026-11-21 |
| 状态 | ✅ 权威（RK3576 Android 侧软件架构的唯一来源） |
| 目标板卡 | RK3576（IDO-EVB7608-V1，Android 14）+ Jetson Nano B01/B02（Yocto/L4T，对照基线） |
| 上级文档 | [README](../README.md) |
| 关联文档 | [EAVB-DESIGN](../eavb/EAVB-DESIGN-可行性分析与总体架构.md)、[EAVB-RK3576侧部署指南](../eavb/EAVB-RK3576侧部署指南.md)、[EAVB-Jetson侧部署指南](../eavb/EAVB-Jetson侧部署指南.md) |
| 图表语言 | PlantUML |

---
## 0. 目的与范围

本文档回答一个问题：**RK3576 跑 Android 14 时，软件长什么样、与 Jetson 侧如何对照。**

范围：

1. RK3576 Android 侧的分层软件栈（应用/框架 → native 服务 → 内核/硬件）；
2. 与 Jetson Linux 侧的逐层对照，说明"哪里相同、哪里不同、为什么"；
3. eAVB 跨板音频作为核心跨板特性的数据面契约；
4. 构建/部署上下文（引用环境指南，不重复细节）。

不在范围：量产签名/AVB 定制、OTA、GMS、Android 应用开发细节（见 [GUIDE02](../rk3576/GUIDE02-RK3576-Android开发环境搭建指南.md) 的范围声明）。

---

## 1. 总体架构

```plantuml
@startuml RK3576-Android-软件架构
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

package "RK3576（Android 14，Talker 下行 / Listener 上行 / ASR 宿主）" {
    [第三方 App\n（酷狗等）] as APP3
    [系统音频框架\nAudioFlinger 混音] as MIX
    [系统播放捕获\nAudioRecord(remote_submix)\nshell/root] as CAP
    [自有 App / 框架\nTTS · 音效 · 文件\nAudioRecord · ASR] as APP
    [JNI 桥接\n（PCM 取/送）] as JNI
    [eavb_agent\nnative 服务\nlibavtp + AF_PACKET] as RK_AGENT
    [ptp4l（slave）] as SLAVE
    [NPU 6 TOPS\n（ASR 推理）] as NPU
    APP3 -down-> MIX : 播放
    MIX -down-> CAP : 系统混音 48k/16/2ch
    CAP -down-> RK_AGENT : PCM pipe (stdin)
    APP -down-> JNI : PCM
    JNI -down-> RK_AGENT : 下行源 / 上行汇
    RK_AGENT -up-> NPU : 上行 PCM → VAD → ASR
}

package "Jetson（Yocto/Linux，Listener 下行 / Talker 上行）" {
    [aaf ALSA 插件\nlistener + talker] as AAF
    [PipeWire + WirePlumber\n混音/路由] as PW
    [ES8388 Codec + NS4150B\n喇叭 + 板载 MIC] as CODEC
    [ptp4l（GM）] as GM
    AAF -down-> PW
    PW -down-> CODEC
}

cloud "以太网（点对点直连，eAVB）" as ETH

RK_AGENT -right-> ETH : 下行流A（48k/16/2ch）
ETH -right-> AAF
AAF -left-> ETH : 上行流B（16k/16/1ch）
ETH -left-> RK_AGENT
GM .. ETH : gPTP
SLAVE .. ETH : gPTP

@enduml
```

**数据面两条独立 AVTP 流**：

| 流 | 方向 | Talker | Listener | 参数 | 用途 |
|----|------|--------|----------|------|------|
| 流 A（下行） | RK3576 → Jetson | `eavb_agent` | `aaf_listener` | 48k/16/2ch | TTS/音效/文件/**第三方 App 音乐** → 喇叭 |
| 流 B（上行） | Jetson → RK3576 | `aaf_talker` | `eavb_agent` | 16k/16/1ch | MIC 录音 → ASR |

---

## 2. 硬件基线

来源：IDO-SOM7608-V1 / IDO-EVB7608-V1 规格书、Android 使用手册。

| 项 | RK3576（IDO-EVB7608-V1） | Jetson（CatFinder） |
|----|--------------------------|---------------------|
| 内核/系统 | Linux 6.1.75 + Android 14 | Yocto/L4T |
| SoC | RK3576（8nm，6 TOPS NPU） | Tegra X1 |
| 内存/存储 | LPDDR4（4/6/8/16G）+ eMMC5.1 | — |
| 音频 codec | **ES8388**（声卡 0）+ PDM-MIC 阵列（声卡 1） | **ES8388** + NS4150B 功放 |
| 以太网 | **双千兆 GbE**（eth0/eth1） | 千兆 GbE |
| 无线 | AP6256 WiFi/BT | — |
| 显示 | DP / HDMI-TX 8K / Dual-LVDS / eDP / MIPI | — |

> 关键：RK3576 有**双千兆网口**，eAVB 可独占一路；两端 ES8388 同源，进一步印证"差异在软件接入层、不在硬件层"。

---

## 3. 分层软件栈（RK3576 Android 侧）

| 层 | 组件 | 职责 |
|----|------|------|
| 应用/框架 | TTS / 音效 / 文件 / AudioTrack / AAudio / AudioRecord / ASR App；第三方 App（酷狗等） | 自有 PCM 源与汇、语音识别入口；第三方播放进入系统混音 |
| **系统播放捕获** | **AudioRecord(`remote_submix`)，shell/root 运行（scrcpy 同机制）** | 抓取系统播放混音 PCM（48k/16/2ch），经 stdin pipe 喂给 `eavb_agent` Talker（详见 §6） |
| JNI 桥接 | native 回调/环形缓冲 | Java 层与 native 服务之间的 PCM 交接 |
| **native 服务** | **`eavb_agent`**（root 运行） | AVTP Talker/Listener、PCM 环形缓冲、ASR 接入 |
| 传输库 | `libavtp`（NDK 交叉编译） | AVTP/AF 编解码 |
| 网络 | AF_PACKET socket（EtherType `0x22F0`） | L2 收发 AVTP 帧（需 `CAP_NET_RAW`/root） |
| 时钟 | `ptp4l`（slave，NDK 移植） | gPTP 媒体时钟同步 |
| 内核/硬件 | stmmac GbE、PTP clock（可选）、NPU 6 TOPS | 以太网、硬件时间戳、ASR 推理 |

**核心不对称（★D4）**：Android 没有标准 ALSA-lib 插件机制，无法像 Jetson 那样直接挂 `aaf` 插件；
因此 RK3576 侧以 native NDK 服务 `eavb_agent` 承担全部 AVTP 端点职责。

---

## 4. Jetson 参考架构（Linux 侧）

| 层 | 组件 |
|----|------|
| 时钟 | `linuxptp`/`ptp4l`（GM） |
| AVTP 库 | `libavtp`（系统包） |
| 音频接入 | **`aaf` ALSA 插件**（libavtp 自带） |
| 音频栈 | PipeWire + WirePlumber（混音/路由） |
| 硬件 | ES8388 codec + NS4150B 功放 + 板载 MIC |

Jetson 侧**不改动现有 ES8388 + PipeWire 音频栈**，只在其上新增 AVTP 网络端点（`aaf_listener` / `aaf_talker`），
`aplay -L` / `arecord -L` 即见端点，经 `pw-link` 并入本地音频图。

---

## 5. 双侧逐层对照（核心）

| 层 | Jetson（Linux） | RK3576（Android） | 差异性质 |
|----|----------------|-------------------|---------|
| 时钟同步 | `ptp4l`（GM） | `ptp4l`（slave，NDK 移植） | 角色相反，复杂侧放 Linux |
| AVTP 库 | `libavtp` 系统包 | `libavtp` NDK 交叉编译 | 仅构建方式不同 |
| 音频接入 | `aaf` ALSA 插件 → PipeWire → ES8388 | 系统播放捕获(`remote_submix`) + `eavb_agent` native → AAudio/AudioTrack/AudioRecord/ASR | **本质差异（★D4）** |
| 以太网 | AF_PACKET（0x22F0） | AF_PACKET（0x22F0） | 同；Android 侧需 root/CAP_NET_RAW |
| 上层 | 无需改动 | JNI 桥接 + ASR 预留 | Android 侧更重 |

---

## 6. 下行 PCM 源：第三方 App 音频捕获（方案 A）

> 回答：Android 侧用**酷狗等第三方 App** 播放音乐，能否走 eAVB 到 Jetson 喇叭？
> 结论：传输层（流 A 48k/16/2ch）已就绪，缺的是"把第三方 App 的播放 PCM 抓进 `eavb_agent`"这一环；
> 采用 **AudioRecord `remote_submix` 系统播放捕获**（方案 A）补上即可，该机制已被本仓库的 scrcpy 远程桌面方案在 RK3576 上验证可行。

### 6.1 为什么不能直接支持

第三方 App（酷狗）的音频走 Android 标准链路，与 `eavb_agent` 没有交点：

```
酷狗 → AudioTrack/AAudio → AudioFlinger → audio HAL → RK3576 本地 ES8388 喇叭
```

当前 `eavb_agent --talker` 的 PCM 输入只支持**文件或 stdin**（见 §8 命令行契约），文档原设想的
"JNI 从 App 层取 PCM"是给**自有 App**（TTS / 音效 / 文件）用的。要让第三方 App 音频走 EAVB，
必须在中间插入一个"系统播放捕获"钩子，把系统混音抓出来 pipe 给 `eavb_agent`。

### 6.2 方案选型

| 方案 | 机制 | 优点 | 缺点 | 结论 |
|------|------|------|------|------|
| **A. `remote_submix` 系统播放捕获** | `AudioRecord` 打开隐藏源 `AUDIO_SOURCE_REMOTE_SUBMIX`（=8），抓整个系统播放混音 | 抓系统混音（48k/16/2ch，与流 A 零转码匹配）；绕过第三方 App 的"禁止被录制"开关；无需每次弹授权框；**scrcpy 已在本板验证** | 需系统权限 `CAPTURE_AUDIO_OUTPUT`（普通 App 不可得）；抓到的是全部正在播放的声音，非单 App | ✅ **选定** |
| B. `AudioPlaybackCapture` 公开 API（API 29+） | `AudioPlaybackCaptureConfiguration` + 录音流，可按 UID 指定 App | 公开 API；可只抓酷狗 | 需前台 `mediaProjection` 服务 + 每次会话弹用户授权框；目标 App 须声明 `allowAudioPlaybackCapture="true"`，酷狗等音乐 App 可能关闭 | 备选（仅当确认酷狗未关捕获开关） |

> **方案 A 的权限依赖**：`CAPTURE_AUDIO_OUTPUT` 是 `signature|privileged` 权限，普通三方 App 无法获取；
> 在 **userdebug + root** 环境下，可用 `app_process` 以 `shell` uid 运行捕获服务（与 scrcpy server 同一套路）拿到该权限。
> 量产需收敛为系统/privileged 应用或定制 SELinux 域（见 §10 风险）。

### 6.3 参数匹配（零转码）

| 项 | 系统混音（`remote_submix` 抓到） | 流 A 契约（★D3） | 匹配 |
|----|--------------------------------|------------------|------|
| 采样率 | 48000 Hz（ES8388 native rate，AudioFlinger 已把 44.1k 等重采样到 48k） | 48000 Hz | ✅ |
| 位深 | S16 | 16 bit S16_LE | ✅ |
| 声道 | 立体声 | 2ch | ✅ |

### 6.4 最小落地路径（复用现有一切）

```text
酷狗播放
   │  (系统混音)
   ▼
AudioRecord(remote_submix, 48k/16/2ch)   ← 新增捕获服务（shell/root uid）
   │  PCM pipe
   ▼
eavb_agent --talker --if eth0 --stream-id ..:0001 --rate 48000 --ch 2 --dst-mac <Jetson> -
   │  AVTP 流 A
   ▼
Jetson aaf_listener → PipeWire → ES8388 喇叭
```

只需新增第一步的**捕获服务**（native 或 `app_process` Java），`eavb_agent`、Jetson 侧、传输契约均无需改动。

### 6.5 使用约束与注意事项

1. **本地喇叭与 Jetson 同时响**：`remote_submix` 抓的是送往本地喇叭的混音，默认 RK3576 本地喇叭与 Jetson 喇叭会同时发声。
   若只想 Jetson 响，需把默认音频输出路由到静音 / null 设备（或调低本地音量）——这步比捕获本身更重，按需处理。
2. **gPTP 先跑通**：音乐对抖动比 TTS 敏感，建议先完成 EAVB-DESIGN §7 的 P1 gPTP 同步，再叠加音乐流，避免爆音 / 丢帧。
3. **抓的是全量混音**：若需"只让酷狗走 EAVB、其他本地声音不外放"，方案 A 不便按 UID 过滤，需评估方案 B 或自定义音频策略。

---

## 7. eAVB 数据面契约

| 项 | 值 |
|----|----|
| EtherType | `0x22F0` |
| 目的 MAC | 点对点单播（Talker 填对端 MAC）；Listener 按 `stream_id` 过滤 |
| `stream_id` | 流 A `..:0001`、流 B `..:0002`（64-bit，两端须一致） |
| `frames_per_pdu` | 6（流 A = 125µs@48k；流 B = 375µs@16k） |
| `avtp_timestamp` | Talker = 当前 gPTP 时间 + MTT |
| `seq_num` | 每帧递增，Listener 检 gap 上报丢包 |

音频参数契约（★D3）：下行 48k/16/2ch（匹配 ES8388 立体声）；上行 16k/16/1ch（匹配 ASR 标准输入，零转码）。

---

## 8. `eavb_agent` 组件契约

命令行双模式：

```text
# 下行 Talker：发流 A 给 Jetson
eavb_agent --talker   --if eth0 --stream-id ..:0001 --fmt s16le --rate 48000 --ch 2 --dst-mac <Jetson_MAC> < input.pcm

# 上行 Listener：收流 B，落地文件或送入 ASR
eavb_agent --listener --if eth0 --stream-id ..:0002 --fmt s16le --rate 16000 --ch 1 [--out out.pcm] [--asr sherpa-onnx]
```

接口契约（只列结构，不写实现）：

| 函数 | 职责 |
|------|------|
| `eavb_talker_init` / `eavb_talker_send` | 打开 AF_PACKET，初始化 AAF Talker，按 `frames_per_pdu` 打包发送 |
| `eavb_listener_init` / `eavb_listener_recv` | 绑定 0x22F0，校验 stream_id/seq_num，解出 PCM |
| `eavb_talker_close` / `eavb_listener_close` | 释放会话 |

PCM 环形缓冲契约：

```c
struct eavb_pcm_buf {
    int16_t *data;     /* 交织 PCM（S16_LE） */
    size_t   frames;   /* 帧数（每帧 = ch 个采样） */
    uint32_t rate;
    uint8_t  channels;
};
```

ASR 前向：`eavb_agent --listener` 的上行输出 → VAD（静音过滤）→ 识别引擎。
候选引擎：Sherpa-ONNX（RKNN/CPU）、Whisper（RKLLM/onnxruntime）、FunASR/Paraformer（RKNN）。

---

## 9. 构建/部署上下文

| 项 | 说明 | 权威文档 |
|----|------|---------|
| Android SDK 获取 | 厂商整包 `rk3576_android14`，`lunch rk3576_u-userdebug` | [GUIDE02](../rk3576/GUIDE02-RK3576-Android开发环境搭建指南.md) |
| Docker 编译 | WSL2 容器 `rk3576-android14:22.04`，`./build.sh -UKAu -J8` | [GUIDE03](../rk3576/GUIDE03-RK3576-Android14-Docker编译指南.md) |
| 烧录 | 整包 `update.img`（GPT + 动态分区，禁止单分区升级） | [GUIDE04](../rk3576/GUIDE04-RK3576-镜像烧录指南.md) |
| native 服务部署 | `ndk-build`/CMake 链接 libavtp，`adb push` 后 `su -c` 运行 | [EAVB-RK3576侧部署指南](../eavb/EAVB-RK3576侧部署指南.md) |

> 注意：Android 使用 GPT + 动态分区（`super`/`dtbo`/`vbmeta`/`vendor_boot`），与 Linux 的 `parameter.txt` 不是同一套，**只能整包升级**。

---

## 10. 待确认与风险

| 编号 | 事项 | 影响 | 建议 |
|------|------|------|------|
| Q1 | RK3576 内核是否使能 `CONFIG_PTP_1588_CLOCK` | gPTP 硬/软时间戳精度 | 先 `adb shell ls /sys/class/ptp/` 验证；无则首期软时间戳 |
| Q4 | 下行 PCM 源：自有 App（TTS/音效/文件）走 JNI；第三方 App（酷狗等）走 `remote_submix` 系统播放捕获（方案 A，见 §6） | `eavb_agent` Talker 取数接口 | ✅ 方案已选定：新增捕获服务以 shell/root uid 抓系统混音，pipe 给 Talker stdin |
| D3 | native 服务权限方案 | AF_PACKET 权限/SELinux | 首期 userdebug root，量产收敛 SELinux |
| R1 | 内核无 PTP 硬件时间戳 | 精度下降 | 软时间戳降级 |
| R2 | AF_PACKET 权限/SELinux 拦截 | 无法收发 | root 运行 / 放行 SELinux |
| R6 | 系统播放捕获需 `CAPTURE_AUDIO_OUTPUT`（signature\|privileged），普通 App 不可得 | 第三方 App 音频无法走 EAVB | userdebug 下以 shell uid 经 `app_process` 运行（scrcpy 同套路）；量产收敛为系统/privileged 应用 |
| R7 | `remote_submix` 抓全量混音，本地喇叭与 Jetson 同时发声 | 不想本地响时需额外处理 | 按需把默认输出路由到静音/null 设备或调音量；需单 App 隔离则评估方案 B |

完整清单见 [EAVB-ISSUES](../eavb/EAVB-ISSUES-问题与待确认事项记录.md)。

---

## 11. 参考

- [EAVB-DESIGN-可行性分析与总体架构](../eavb/EAVB-DESIGN-可行性分析与总体架构.md) — eAVB 单一权威
- [EAVB-RK3576侧部署指南](../eavb/EAVB-RK3576侧部署指南.md)
- [EAVB-Jetson侧部署指南](../eavb/EAVB-Jetson侧部署指南.md)
- [EAVB-联调与验证指南](../eavb/EAVB-联调与验证指南.md)
- libavtp（AVnu）：https://github.com/AVnu/libavtp
- linuxptp：https://github.com/richardcochran/linuxptp
- Jetson 音频域权威：`yocto-jetson/docs/SWOAD/Audio-SFAD/Audio-SFAD.md`
