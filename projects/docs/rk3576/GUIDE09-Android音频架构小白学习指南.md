# GUIDE09 — Android 音频架构小白学习指南（结合本项目 eAVB）

| 项 | 内容 |
|------|------|
| 文档版本 | v0.1 |
| 日期 | 2026-11-21 |
| 状态 | 📘 学习材料（配合 [DOC-RK3576-Android软件架构](DOC-RK3576-Android软件架构.md) 附录 A 阅读） |
| 适用读者 | Android / 音频系统小白，想搞懂"Android 上声音从哪来、到哪去、本项目怎么把声音偷出来发到 Jetson" |
| 权威来源 | AOSP 官方 [Android Audio 架构](https://source.android.com/docs/core/audio) + 本仓库本地 AOSP 源码 `Android14/` |

## 0. 这份文档怎么读

你是 Android 小白，没关系。这份文档不讲 App 怎么写 UI，只讲一件事：**在 Android 里，一段声音（音乐、语音）是怎么从 App 走到喇叭的，以及本项目（eAVB）是怎么在这条路上"插一脚"，把声音搬到另一块板子上的。**

阅读顺序：

1. **第 1 部分**：先搞懂 Android 官方的音频长什么样——7 层栈，一层一层讲，每层都告诉你"它是什么 / 干什么 / 源码在哪 / 和本项目有什么关系"。
2. **第 2 部分**：补几个小白必懂的概念（混音、路由、HAL、PCM），不然后面会懵。
3. **第 3 部分**：回到本项目，看 RK3576 侧的 eAVB 软件栈每一层是怎么插进 Android 音频栈的（对应架构文档 §3）。
4. **第 4 部分**：把前面串起来——看一段声音"从酷狗点击播放到 Jetson 喇叭出声"的完整旅程。
5. **第 5 部分**：排障速查，没声音 / 爆音时从哪层查起。
6. **第 6 部分**：想继续深入该看什么。

> 🔍 **证据约定**：文中提到的源码路径，都在本仓库 `Android14/`（完整 AOSP）或 `eavb/` 下可直接找到；已核对存在的才会写。

---

## 1. Android 官方音频架构：7 层栈（自上而下）

Android 的音频系统是**分层**的，上层只管"我要播放/录音"，下层负责"真正和硬件打交道"。层与层之间通过 well-defined 的接口通信，好处是：App 不用关心你用的是什么喇叭芯片，换硬件不用改 App。

下面这张图是完整的 Android 音频栈（左），以及本项目 eAVB 插进去的位置（右）：

```plantuml
@startuml Android-Audio-Stack
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

package "Android 音频框架（自上而下）" {
    [应用框架\nandroid.media\nAudioTrack/AAudio/AudioRecord] as APPFW
    [JNI] as JNI
    [Native 框架\nlibmedia / libaudioclient / libaaudio] as NATIV
    [Binder IPC\nIAudioFlinger / IAudioPolicyService] as BINDER
    [媒体服务 audioserver\nAudioFlinger（混音）\nAudioPolicyService（路由）] as MEDIA
    [Audio HAL\nhardware/interfaces/audio] as HAL
    [内核驱动\nALSA / tinyalsa + stmmac 网卡] as KERN
    APPFW -down-> JNI
    JNI -down-> NATIV
    NATIV -down-> BINDER
    BINDER -down-> MEDIA
    MEDIA -down-> HAL
    HAL -down-> KERN
}

package "本项目插入点" {
    [第三方 App\n（酷狗等）] as APP3
    [系统播放捕获\nAudioRecord(remote_submix)\nshell uid] as CAP
    [自有 App / JNI\n（TTS / 音效 / 文件）] as OWN
    [eavb_agent\nlibavtp + AF_PACKET] as AGENT
}

APP3 -down-> APPFW : 播放
APPFW ..> MEDIA : 输出混音
MEDIA ..> CAP : remote_submix 抓系统混音
OWN -down-> AGENT : PCM（JNI）
CAP -down-> AGENT : PCM pipe（stdin）
AGENT -down-> KERN : AF_PACKET → 以太网

@enduml
```

下面逐层展开。

### 1.1 应用框架层（Application framework）

**一句话**：App 代码接触音频的唯一入口，全是 Java/Kotlin API。

**它干什么**：你写的 App 想放音乐、录音，只能调用这里的类。最常用的三个：

| 类 | 作用 | 类比 |
|----|------|------|
| `AudioTrack` | 播放 PCM 原始音频（最底层的播放 API） | 把一帧帧声音数据"推"给系统 |
| `AudioRecord` | 录音，拿到 PCM 原始音频 | 从系统"拉"一帧帧声音数据 |
| `AAudio` | 比 AudioTrack 更现代、更低延迟的播放/录音 API（C/C++） | AudioTrack 的升级版 |

> 酷狗、网易云这些 App 内部最终也是调到 `AudioTrack` 或 `AAudio`，只是外面包了一层自己的播放器逻辑（解码 MP3、播放列表等）。

**源码在哪**（本仓库 `Android14/`）：
- Java API：`frameworks/base/media/java/android/media/`（`AudioTrack.java`、`AudioRecord.java`、`AudioManager.java` 都在这）
- 官方说明：https://developer.android.com/reference/android/media/package-summary

**和本项目的关系**：
- 酷狗就在这一层播放（我们改不了它，所以要从下层"偷"）。
- 本项目的 ASR App 也在这一层，用 `AudioRecord` 录上行语音。
- 本项目新增的**系统播放捕获**（第 3 部分会讲）也是用 `AudioRecord`，只不过开的是一个特殊的"源"。

### 1.2 JNI 层

**一句话**：Java 和 C/C++ 之间的翻译官。

**它干什么**：Android 的 App 是 Java/Kotlin 写的，但音频的重活（混音、编解码）是 C/C++ 写的（性能原因）。JNI 就是让 Java 能调用 C/C++、C/C++ 能回调 Java 的桥梁。

比如 `AudioTrack.write()`（Java）内部会通过 JNI 调到 native 的 `android_media_AudioTrack_write()`，再往下走。

**源码在哪**：
- `frameworks/base/core/jni/`（通用 JNI）
- `frameworks/base/media/jni/`（`android_media_AudioTrack.cpp`、`android_media_AudioRecord.cpp`）

**和本项目的关系**：本项目**自有 App**（TTS / 音效 / 文件播放）要把 PCM 喂给 `eavb_agent`，就是走 JNI——Java 层把 PCM 数据通过 JNI 交给 native 服务（见架构文档 Q4，目前待实现）。第三方 App（酷狗）我们走不到它的 JNI，所以用另一套办法（remote_submix）。

### 1.3 Native 框架层（Native framework）

**一句话**：Java 层音频 API 的 C/C++ 版本，是 App 进程和媒体服务之间的"客户端代理"。

**它干什么**：App 进程不能直接操作音频硬件，真正干活的是另一个叫 `audioserver` 的系统进程（下一层讲）。App 进程里的 native 代码就是个"代理"，通过 Binder 把请求转发给 `audioserver`。

关键库：
- `libmedia`：最基础的媒体 native 接口
- `libaudioclient`：音频客户端代理（`AudioSystem`、`IAudioFlinger`、`IAudioPolicyService` 的客户端实现）
- `libaaudio`：AAudio 的 native 实现

**源码在哪**：`frameworks/av/media/`（`libmedia/`、`libaudioclient/`、`libaaudio/`）

**和本项目的关系**：`eavb_agent` 目前是独立 native 程序，**不依赖**这一层（它直接从 stdin 拿 PCM、直接用 AF_PACKET 发包）。如果未来想让 `eavb_agent` 直接用 AAudio 从系统取数，就会用到 `libaaudio`。

### 1.4 Binder IPC 层

**一句话**：Android 的跨进程通信（IPC）机制，让 App 进程能调用 `audioserver` 进程里的函数。

**它干什么**：Android 里每个 App 跑在自己的进程里，系统服务（如音频服务）跑在另一个进程。进程之间不能直接调用对方的函数，必须通过 Binder。你可以把它理解成"远程函数调用"——App 调 `AudioTrack.write()`，看起来像本地调用，实际上 Binder 把参数打包送到 `audioserver` 进程执行，再把结果送回来。

音频相关的两个核心 Binder 接口（类名以 `I` 开头表示 Interface）：
- `IAudioFlinger`：和混音/回放/录音服务打交道
- `IAudioPolicyService`：和路由策略服务打交道

**源码在哪**：接口定义在 `frameworks/av/media/libaudioclient/include/`、`frameworks/av/media/libmedia/`

**和本项目的关系**：理解这一层是为了排障——当 App 播放没声音时，要分清是 App 进程的问题，还是 `audioserver` 进程没收到请求（Binder 没通）。本项目 `remote_submix` 能抓到混音，本质也是通过 Binder 向 AudioFlinger 请求了一个特殊的录音源。

### 1.5 媒体服务层（Media server）—— 整个音频栈的核心

**一句话**：跑在 `audioserver` 系统进程里，是真正决定"声音怎么混、送到哪"的大脑。分成两个服务：**AudioFlinger** 和 **AudioPolicyService**。

这一层最重要，小白务必理解。

#### AudioFlinger：混音器 + 播放器 + 录音机

**它干什么**：
- 所有 App 的播放请求最终都到 AudioFlinger。它把**多路 App 的声音混成一路**（比如你一边放音乐一边收到微信提示音，两个声音会叠在一起），再送给硬件。
- 管理播放线程（`PlaybackThread` / `MixerThread`）和录音线程（`RecordThread`）。
- 高性能场景用 `FastMixer` / `FastCapture`（低延迟通路）。
- 最终通过 Audio HAL 把数据写进硬件（或从硬件读出来）。

> 🔑 **关键认知**：你在 RK3576 上同时打开酷狗和系统音效，本地喇叭听到的是混在一起的声音——这个"混"就是 AudioFlinger 干的。本项目 `remote_submix` 偷到的"系统混音"，就是 AudioFlinger 混好、正准备送给本地喇叭的那一帧帧数据。

**源码在哪**：`frameworks/av/services/audioflinger/`
- 核心：`AudioFlinger.cpp`（服务主体）
- 线程：`Threads.cpp`
- 轨道（每个 App 的一路声音叫一个 Track）：`Tracks.cpp`
- 快速混音：`FastMixer.cpp`

#### AudioPolicyService：路由策略官

**它干什么**：决定声音**走哪个设备**。比如：
- 插了耳机，音乐就走耳机不喇叭——这是 AudioPolicyService 路由的。
- 打电话时声音走听筒——也是它决定的。
- 哪个 App 的声音优先级高、能不能打断别的声音（音频焦点）。

真正做决策的是它里面的 `AudioPolicyManager`。

**源码在哪**：`frameworks/av/services/audiopolicy/`
- `managerdefault/AudioPolicyManager.cpp`（路由决策核心，文件很大）
- `service/AudioPolicyService.cpp`

**和本项目的关系**：
- `remote_submix`（系统播放捕获）的实现就挂在 AudioFlinger / AudioPolicyService 里——它把"输出混音"回环成一个特殊的录音源，让 `AudioRecord` 能读到。投屏（scrcpy）转发音频就是用这个。
- 如果想让"声音只走 EAVB、本地喇叭不响"，就要在 AudioPolicyService 层把默认输出路由到一个静音/null 设备（见架构文档 R7，较复杂）。

### 1.6 Audio HAL 层（硬件抽象层）

**一句话**：媒体服务和具体硬件之间的"标准接口"，OEM（芯片厂/设备厂）必须实现自己的 HAL。

**它干什么**：AudioFlinger 不能直接写喇叭硬件，因为不同板子的音频芯片（codec）不一样。Android 定义了一套标准接口叫 Audio HAL，AudioFlinger 只调这套接口；具体怎么操作 codec（比如瑞芯微的 ES8388），由 OEM 在 HAL 实现里写。这样 Android 框架不用改，换 codec 只要换 HAL 实现。

> 类比：HAL 就像 USB 接口标准——系统只认 USB，具体是 U 盘还是鼠标，由设备自己实现 USB 协议。

**两种接口形式**（Android 14 都有）：
- 新版 **AIDL HAL**：`hardware/interfaces/audio/aidl/`（`core/` 核心接口、`effect/` 音效）
- 旧版 **HIDL HAL**：`hardware/interfaces/audio/` 下的 `2.0/4.0/5.0/6.0/7.0/7.1`（逐步被 AIDL 取代）

**源码在哪**：接口定义 `hardware/interfaces/audio/`；RK 的具体实现在 vendor 区（本仓库 `Android14/hardware/` 或 RK BSP 里）。

**和本项目的关系**：
- 本地 ES8388 喇叭走的是 RK 的 vendor Audio HAL。
- **本项目不改 HAL**——我们不碰本地音频通路，而是在它"上游"（AudioFlinger 混音处）把数据偷一份出来，通过网卡（AF_PACKET）发到 Jetson。所以即使 HAL 有问题，也不影响 eAVB 通路（反之亦然）。

### 1.7 内核驱动层（Kernel driver）

**一句话**：最底层，直接和硬件寄存器打交道。

**它干什么**：Audio HAL 调下来，最终是内核驱动在操作硬件。Android 音频通常用 **ALSA**（Advanced Linux Sound Architecture）这套 Linux 音频驱动框架；用户态访问 ALSA 的轻量库叫 **tinyalsa**（`external/tinyalsa`），比完整的 ALSA-lib 小，适合嵌入式。

> 本项目里音频和网卡是两套独立的内核驱动，互不干扰：
> - 声音 → ALSA → ES8388 codec
> - EAVB 数据 → stmmac 网卡驱动 → 以太网口

**源码在哪**：内核源码（ALSA 驱动在 `sound/` 目录）；用户态库 `external/tinyalsa/`

**和本项目的关系**：`eavb_agent` 用 `AF_PACKET` 原始套接字直接经网卡驱动发以太网帧，**不经过**音频内核驱动。所以 eAVB 通路和音频内核驱动是两条独立的路。

### 1.8 一条声音的完整旅程（串讲）

把 7 层串起来，看**原生播放**（酷狗 → 本地喇叭）的调用链：

```text
酷狗 App
  │  AudioTrack.write(bytes)          [1.1 应用框架层 - Java]
  ▼
android_media_AudioTrack_native_write  [1.2 JNI 层]
  ▼
AudioTrack::write (libaudioclient)     [1.3 Native 框架层]
  │  通过 Binder IAudioFlinger          [1.4 Binder IPC 层]
  ▼
audioserver 进程：
  AudioFlinger::Track::write           [1.5 媒体服务层]
  → MixerThread 把多路 Track 混音 + 重采样到 48k
  ▼
Audio HAL stream_out->write()          [1.6 Audio HAL 层]
  ▼
内核 ALSA 驱动 → ES8388 codec → 喇叭    [1.7 内核驱动层]
```

记住这条链，后面第 4 部分看本项目怎么"半路截胡"就一目了然了。

---

## 2. 小白必懂的几个概念

### 2.1 PCM、采样率、位深、声道

数字音频的本质是一串数字（PCM，脉冲编码调制）：

- **采样率**：每秒采多少次样。48000 Hz = 每秒 48000 个点。越高声音越细腻，但数据量越大。本项目下行流 A 是 **48000 Hz**（音乐常用 44.1k/48k，Android 会重采样到 48k）。
- **位深**：每个采样点用多少位表示。16 bit = 每个点 2 字节（S16_LE，小端）。本项目用 **16 bit**。
- **声道**：1 = 单声道（mono，语音够用），2 = 立体声（stereo，音乐需要左右声道）。本项目下行 **2 声道**，上行 **1 声道**。

所以流 A 的一帧 = 2 声道 × 2 字节 = 4 字节；1 秒 = 48000 × 4 = 192000 字节 = 1536 kbps（和架构文档 ★D3 一致）。

### 2.2 什么是"混音"（AudioFlinger 的核心活）

多个 App 同时放声音时，AudioFlinger 把它们的 PCM 数据**逐点相加**，合成一路送给喇叭。这就是为什么你能同时听到背景音乐和提示音。本项目偷的就是这路"混好的"数据——所以抓到的是所有正在播放的声音，不是单一 App（详见 3.2）。

### 2.3 什么是"路由"（AudioPolicyService 的活）

声音产生后，送到哪个设备（喇叭/耳机/听筒/蓝牙）？这叫路由，由 AudioPolicyService 的 AudioPolicyManager 决定。插耳机自动切换就是路由策略。

### 2.4 什么是 HAL，为什么要这一层

HAL = 硬件抽象层。Android 框架通过一套标准接口和硬件通信，具体硬件怎么驱动由厂商实现。好处：框架和硬件解耦，App 不用管硬件型号。

### 2.5 `stream_type` vs `audio_attributes` / `usage`（重要演进）

早期 Android 用 `stream_type`（如 `STREAM_MUSIC`、`STREAM_RING`）区分声音类型，策略（音量、路由）基于它。**新版本 Android 的策略核心已转向 `audio_attributes_t` / `usage`**（如 `USAGE_MEDIA`、`USAGE_VOICE_COMMUNICATION`），更精细；`stream_type` 现在主要做兼容和音量组映射。排障 AudioPolicyManager 路由问题时，以 attributes/usage 为主。枚举定义在 `system/media/audio/include/system/audio.h`、`audio_policy.h`。

### 2.6 进程视角：为什么 App 和音频服务不在一个进程

- **App 进程**：跑你的 App，包含应用框架 + JNI + native 客户端代理。
- **`audioserver` 进程**：跑 AudioFlinger + AudioPolicyService，是系统服务，开机就起，所有 App 共享。
- 两个进程通过 Binder 通信。

这样设计的好处：一个 App 崩溃不会搞挂整个音频系统；音频策略全局统一管理。

---

## 3. 本项目 eAVB 栈：RK3576 侧怎么在 Android 音频栈里"插一脚"

第 1 部分是 Android **原生**的音频栈。本项目要做的是：把 RK3576 上播放的声音，**不送本地喇叭，而是通过以太网送到 Jetson**。为此我们在原生栈旁边搭了一套自己的软件栈（对应架构文档 §3），下面逐层讲。

### 3.1 应用 / 框架层

**是什么**：RK3576 上跑的 App。分三类：

| 类型 | 例子 | 音频角色 |
|------|------|----------|
| 第三方 App | 酷狗、网易云 | 下行源（播放音乐，我们偷它的声音） |
| 自有 App | TTS、音效、文件播放 | 下行源（自己产生 PCM，走 JNI 直接喂 eavb_agent） |
| ASR App | 语音识别 App | 上行汇（接收 Jetson 麦克风的语音做识别） |

**和 Android 音频栈的关系**：都在 1.1 应用框架层。第三方 App 我们改不了它的代码，所以必须从下层偷；自有 App 我们能改，可以走 JNI 直接把 PCM 交给 eavb_agent。

### 3.2 系统播放捕获层（remote_submix）—— 本项目的关键创新

**是什么**：一个小程序，用 `AudioRecord` 打开一个叫 `REMOTE_SUBMIX` 的特殊音频源，把**整个系统正在播放的混音**读出来，通过 stdout 管道喂给 `eavb_agent`。

**为什么能抓到酷狗的声音**（小白重点理解）：
- 回顾 1.5：所有 App 的声音都先到 AudioFlinger 混音，混好后准备送本地喇叭。
- Android 提供了一个隐藏的录音源 `AUDIO_SOURCE_REMOTE_SUBMIX = 8`，它就是把"AudioFlinger 混好、正准备送喇叭的那一帧帧数据"回环出来，假装成一个"麦克风"让 `AudioRecord` 读。
- 所以 `AudioRecord` 读到的不是真麦克风，而是**系统里所有正在播放的声音的混音**——酷狗、系统音效全在里面。

> 这个机制不是我们发明的，是 Android 自带的，**投屏（scrcpy）转发 Android 声音到电脑就是用它**。本仓库 `remote-desktop/` 里的 scrcpy 已经在 RK3576 上验证这条路走得通，所以我们复用它。

**权限要求**：`REMOTE_SUBMIX` 需要系统权限 `CAPTURE_AUDIO_OUTPUT`（普通 App 拿不到）。但 `adb shell` 的 `shell` 用户天生有这个权限，所以用 `app_process` 以 shell 身份跑捕获程序即可，不用 root、不用改 SELinux。

**代码落点**：最小实现骨架见 [部署指南 §6](../eavb/EAVB-RK3576侧部署指南.md)，核心就几行：

```java
AudioRecord rec = new AudioRecord(
    8,                          // SOURCE_REMOTE_SUBMIX（隐藏常量）
    48000, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT, bufSize);
rec.startRecording();
while (...) {
    int n = rec.read(buf, 0, buf.length);
    System.out.write(buf, 0, n);   // 裸 PCM → stdout，pipe 给 eavb_agent
}
```

**抓到的参数**：48000 Hz / 16 bit / 2 声道 S16_LE，和下行流 A 完全一致（AudioFlinger 已重采样到 48k），零转码直接喂 Talker。

**和 Android 音频栈的关系**：在 1.5 AudioFlinger 处旁路取数，不碰 1.6 HAL 和 1.7 内核音频驱动。

**局限**（架构文档 R7）：抓的是全量混音，本地喇叭和 Jetson 会同时响；想只让 Jetson 响，要在 1.5 AudioPolicyService 层把默认输出改到静音设备（较复杂）。

### 3.3 JNI 桥接层

**是什么**：Java（自有 App）和 C/C++（eavb_agent）之间传 PCM 的桥。

**状态**：架构文档 Q4 标记为**待实现**——目前自有 App 的 PCM 还没接进 eavb_agent，当前下行源主要靠 3.2 的系统播放捕获。未来实现时，自有 App 生成的 PCM 经 JNI 写入 eavb_agent 的环形缓冲。

### 3.4 native 服务层：`eavb_agent`

**是什么**：本项目的核心 native 程序，C 语言写的，跑在 RK3576 上，负责把 PCM 打包成 AVTP 以太网帧发出去（下行 Talker），或收 AVTP 帧解出 PCM（上行 Listener）。

**代码落点**：
- 主程序：[`eavb/eavb_agent/eavb_agent.c`](file:///home/jluo/yocto-rk3576/eavb/eavb_agent/eavb_agent.c)
  - `SAMPLE_SIZE 2`（S16_LE）、`FRAMES_PER_PDU 6`（每包 6 帧，Class A 节奏）、`ETH_P_TSN 0x22F0`（AVTP 以太类型）
- 交叉编译：[`eavb/build.sh`](file:///home/jluo/yocto-rk3576/eavb/build.sh) → 产物 `eavb_agent`
- 部署：[`eavb/deploy.sh`](file:///home/jluo/yocto-rk3576/eavb/deploy.sh) → push 到 `/data/local/tmp/`
- 测试数据：`eavb/test_data/test_48k_stereo.pcm`、`test_16k_mono.pcm`

**运行角色**（命令行 `--talker` / `--listener` 二选一）：

| 角色 | 方向 | 输入 | 输出 |
|------|------|------|------|
| Talker | RK3576 → Jetson（下行/音乐） | 文件或 stdin 的 PCM | 经 AF_PACKET 发 AVTP 流 A |
| Listener | Jetson → RK3576（上行/语音） | 收 AVTP 流 B | 解出 PCM 写文件或 stdout → ASR |

**为什么要 root**：它用 `AF_PACKET` 原始套接字（3.6 讲），需要 `CAP_NET_RAW` 权限，所以以 root 运行。

**和 Android 音频栈的关系**：`eavb_agent` 完全在 Android 原生音频栈**之外**，是个独立进程，只通过 3.2 的管道拿到 PCM，然后走自己的网络通路。

### 3.5 传输库层：`libavtp`

**是什么**：一个开源 C 库，负责把 PCM 数据封装成 AVTP（Audio Video Transport Protocol，IEEE 1722）协议帧，以及反向解析。AVTP 是 eAVB 网络传输音频的标准协议。

**代码落点**：
- 源码：[`eavb/libavtp/`](file:///home/jluo/yocto-rk3576/eavb/libavtp)（本项目内置的源码，用 AOSP 预编译工具链直编静态库）
- 头文件：`avtp.h`、`avtp_aaf.h`（AAF = AVTP Audio Format，PCM 透传格式）
- 交叉编译方法见 [部署指南 §1](../eavb/EAVB-RK3576侧部署指南.md)

**和 Jetson 侧的兼容性**：Jetson 侧用同名 `libavtp` 的 ALSA 插件（`aaf_listener` / `aaf_talker`），两边线格式逐字节对齐（架构文档 ★D3）。

### 3.6 网络层：AF_PACKET 原始套接字

**是什么**：`eavb_agent` 发数据不用 TCP/UDP 那套高层协议，而是直接在二层（以太网帧）上发，用 Linux 的 `AF_PACKET` 原始套接字，以太类型 `0x22F0`（AVTP/TSN）。

**为什么这样做**：eAVB/TSN 是二层实时音视频协议，要求低延迟、有带宽预留，走 TCP/UDP 反而会引入不确定延迟。直接发原始以太网帧最可控。

**为什么需要 root / SELinux**：`AF_PACKET` 需要 `CAP_NET_RAW` 能力，普通 App 没有，所以 `eavb_agent` 以 root 跑；SELinux 默认可能拦截，需放行（架构文档 R2）。

**代码落点**：`eavb_agent.c` 里的 `socket(AF_PACKET, SOCK_RAW, htons(ETH_P_TSN))`，以及 `eth0` 的绑定。

### 3.7 时钟层：ptp4l（gPTP 同步）

**是什么**：eAVB 要让两端声音播放不卡顿、不爆音，RK3576 和 Jetson 的时钟必须**同步**。用 gPTP（generalized Precision Time Protocol，IEEE 802.1AS）做时间同步，`ptp4l` 是它的 Linux 实现。

**角色**：Jetson 当主时钟（Grandmaster），RK3576 当从时钟（slave），通过以太网交换时间戳把 RK3576 的时钟对齐到 Jetson。

**为什么音乐需要它**：音乐是连续播放的，如果两端时钟有偏差，发端和收端的采样率会逐渐错位，导致缓冲区欠载/溢出 → 爆音。TTS 短句不敏感，音乐长句敏感（架构文档已提醒：叠音乐流前先跑通 gPTP，对应 EAVB-DESIGN 的 P1）。

**状态**：首期可选（可先用软件时间戳降级），音乐场景建议完成。

### 3.8 内核 / 硬件层

**是什么**：底层硬件支撑。
- **stmmac 千兆以太网**：RK3576 集成的网卡，走 3.6 的 AF_PACKET 通路。
- **NPU 6 TOPS**：RK3576 的神经网络单元，跑 ASR 推理（上行语音识别用，不占音频通路）。
- **PTP 硬件时间戳**：网卡支持的话能提高 gPTP 精度（内核可能未暴露，见架构文档 R1）。

**和 Android 音频栈的关系**：和 1.7 的音频内核驱动（ALSA）完全独立——eAVB 走网卡，音频走 codec，两套驱动互不干扰。

---

## 4. 两条声音的完整旅程（把第 1、3 部分串起来）

### 4.1 旅程 A：酷狗音乐 → Jetson 喇叭（下行，本项目核心路径）

```plantuml
@startuml SoundJourney
actor 用户
participant "酷狗 App" as KUGOU
participant "AudioFlinger\n(混音)" as AF
participant "系统播放捕获\nAudioRecord(remote_submix)" as CAP
participant "eavb_agent\n(Talker)" as AGENT
participant "以太网\n(AVTP 流A)" as NET
participant "Jetson\naaf_listener" as JET
participant "Jetson 喇叭" as SPK

用户 -> KUGOU : 点击播放
KUGOU -> AF : AudioTrack.write(PCM)
AF -> AF : 混音 + 重采样到 48k
AF -> CAP : remote_submix 回环\n(系统混音 S16 48k/2ch)
CAP -> AGENT : stdout pipe PCM
AGENT -> NET : libavtp 封 AAF PDU\n(6 帧/PDU, EtherType 0x22F0)
NET -> JET : AVTP 流 A
JET -> SPK : PipeWire → ES8388 出声
note right of AF
  原生路径：AF → Audio HAL → 本地喇叭
  本项目旁路：从 AF 偷出混音 → 网络 → 对面喇叭
end note
@enduml
```

对比 1.8 的原生旅程：本项目在 **AudioFlinger 混音之后、送 HAL 之前**，用 `remote_submix` 截了一份数据出来，绕开本地 HAL，直接上网。所以本地喇叭还会响（原生路径没断），Jetson 也会响（旁路路径）。

### 4.2 旅程 B：Jetson 麦克风 → RK3576 做 ASR（上行）

```text
Jetson 板载 MIC → ES8388 → Jetson aaf_talker
  → 以太网 AVTP 流 B（16k/16/1ch）
  → RK3576 eavb_agent --listener 收帧、libavtp 解出 PCM
  → 写 stdout/文件 → ASR App / NPU 推理 → 识别结果
```

上行是反向的：Jetson 当 Talker，RK3576 当 Listener。参数是 16k/16/1ch（语音识别够用，省带宽）。

### 4.3 原生 vs 本项目对比

| 维度 | 原生（酷狗→本地喇叭） | 本项目（酷狗→Jetson 喇叭） |
|------|----------------------|--------------------------|
| 取数点 | AudioFlinger → HAL | AudioFlinger → remote_submix（旁路） |
| 传输 | 本地 HAL 写 codec | 以太网 AVTP 帧 |
| 是否改 Android 框架 | 否 | 否（利用自带的 remote_submix，不改源码） |
| 本地喇叭是否响 | 响 | 也响（除非静音路由） |
| 时钟要求 | 本地自同步 | 需 gPTP 两端同步 |

---

## 5. 排障速查（小白向：没声音 / 爆音从哪查起）

按"从上到下"逐层定位，先判断卡在哪一层：

| 现象 | 先查这一层 | 检查方法 |
|------|-----------|----------|
| Jetson 完全没声，`tcpdump` 也看不到 AVTP 帧 | 3.6 网络 / 3.4 Talker | `eavb_agent` 是否 root 启动？`--dst-mac`、`--stream-id` 对不对？ |
| 有 AVTP 帧发出但 Jetson 没声 | Jetson 侧 `aaf_listener` | 核对 stream_id 一致、PipeWire 路由到 ES8388（见联调指南） |
| `AudioRecord init failed` 或抓到全是静音 | 3.2 系统播放捕获 | 是否以 `adb shell`（shell uid）跑 `app_process`？RK3576 上有没有 App 真的在播放？ |
| 有声音但断断续续 / 爆音 | 3.7 时钟 + 3.4 缓冲 | 先跑通 gPTP；调大 `--mtt`（jitter buffer）；检查 `bufSize` |
| 本地喇叭和 Jetson 同时响（只想 Jetson 响） | 1.5 AudioPolicyService | 需把默认输出路由到静音/null 设备，或调小本地音量（R7，较复杂） |
| 想只抓酷狗不抓系统音效 | 3.2 局限 | `remote_submix` 抓全量混音，不支持按 App 过滤；需评估 `AudioPlaybackCapture`（API 29，且酷狗需允许被捕获） |

---

## 6. 想继续深入：学习路径与本仓库代码索引

### 6.1 推荐阅读顺序

1. 本文档第 1、2 部分 → 建立音频栈整体认知。
2. AOSP 官方 [Android Audio 架构](https://source.android.com/docs/core/audio) 及子页（`audio-policy` 路由、`audio-latency` 延迟、`terminology` 术语）。
3. 本仓库 [架构文档](DOC-RK3576-Android软件架构.md) 附录 A → 对照表 + 本项目落点。
4. 本仓库 [部署指南 §6](../eavb/EAVB-RK3576侧部署指南.md) → 动手跑通系统播放捕获。
5. 读源码：先 `AudioFlinger.cpp` 看混音，再 `AudioPolicyManager.cpp` 看路由。

### 6.2 本仓库音频相关代码索引

| 想看什么 | 去哪看 |
|----------|--------|
| Android 官方音频栈源码 | `Android14/frameworks/av/services/audioflinger/AudioFlinger.cpp` |
| 路由策略 | `Android14/frameworks/av/services/audiopolicy/managerdefault/AudioPolicyManager.cpp` |
| 客户端代理 / 枚举 | `Android14/frameworks/av/media/libaudioclient/`、`Android14/system/media/audio/include/system/` |
| Audio HAL 接口 | `Android14/hardware/interfaces/audio/aidl/core/` |
| 本项目 eavb_agent 主程序 | [`eavb/eavb_agent/eavb_agent.c`](file:///home/jluo/yocto-rk3576/eavb/eavb_agent/eavb_agent.c) |
| AVTP 协议库 | [`eavb/libavtp/`](file:///home/jluo/yocto-rk3576/eavb/libavtp) |
| 系统播放捕获最小骨架 | [部署指南 §6](../eavb/EAVB-RK3576侧部署指南.md) |
| remote_submix 已验证参考 | [`remote-desktop/`](file:///home/jluo/yocto-rk3576/remote-desktop)（scrcpy 在本板转发音频） |

### 6.3 一句话总结

> Android 音频 = App（Java）→ JNI → native 代理 → Binder → **AudioFlinger 混音 + AudioPolicyService 路由**（audioserver 进程）→ HAL → 内核驱动 → 硬件。
> 本项目 eAVB = 在 AudioFlinger 混音处用 `remote_submix` 旁路取一份 PCM，经 `eavb_agent`（libavtp + AF_PACKET）发到以太网，对端 Jetson 再还原出声。不改动 Android 源码，不碰 HAL。

---

## 参考

- AOSP 官方音频架构总览：https://source.android.com/docs/core/audio
- AOSP 官方音频策略：https://source.android.com/docs/core/audio/audio-policy
- AOSP 官方音频术语：https://source.android.com/docs/core/audio/terminology
- Android 媒体 API 参考：https://developer.android.com/reference/android/media/package-summary
- 本项目架构文档：[DOC-RK3576-Android软件架构.md](DOC-RK3576-Android软件架构.md)（附录 A 为精简对照表）
- 本项目部署指南：[EAVB-RK3576侧部署指南.md](../eavb/EAVB-RK3576侧部署指南.md)

