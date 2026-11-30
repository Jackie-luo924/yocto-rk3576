# EAVB-RK3576侧部署指南 — native 服务 + libavtp + AF_PACKET + AAudio/ASR

> RK3576（Android 14，IDO-EVB7608）侧部署：作为 AVTP Talker（下行播放源）/ Listener（上行录音接收）与 ASR 宿主。
> Android 无标准 ALSA 插件机制，故本侧采用**自研 native NDK 服务 `eavb_agent`**（★D4）。

| 项目 | 内容 |
|------|------|
| 文档版本 | v0.3 |
| 日期 | 2026-11-21 |
| 状态 | ✅ 指南（含已实现产物） |
| 适用板卡 | RK3576（IDO-EVB7608，Android 14 userdebug） |
| 上级文档 | [EAVB-DESIGN-可行性分析与总体架构](EAVB-DESIGN-可行性分析与总体架构.md) |
| 关联文档 | [EAVB-Jetson侧部署指南](EAVB-Jetson侧部署指南.md)、[EAVB-联调与验证指南](EAVB-联调与验证指南.md) |

---

## 0. 前提与目标

| 前提 | 状态 |
|------|------|
| Android 14 已烧录，`adb` 可连（见 `../rk3576/GUIDE04-RK3576-镜像烧录指南.md`） | ⏳ 待接入设备 |
| 交叉工具链：AOSP prebuilt clang + `out/soong/ndk/sysroot`（无需独立 NDK） | ✅ 已验证可编译 aarch64 |
| libavtp 源码已获取（经 `gh-proxy.com` 镜像） | ✅ 已克隆至 `eavb/libavtp` |
| 以太网口可 ping 通 Jetson | 待确认（P0） |

目标：`eavb_agent` 以 root 运行，完成——
- **下行 Talker**：从 PCM 源（TTS/音效/文件/AAudio 录音）取 PCM，封装 AVTP 流 A（48k/16/2ch）发往 Jetson；
- **上行 Listener**：收 Jetson AVTP 流 B（16k/16/1ch），解出 PCM，写入文件或送入 ASR。

---

## 1. 交叉编译 libavtp（静态库）

### 1.1 获取源码

GitHub 直连在沙箱内不可达，使用镜像代理克隆（源码已就位 `eavb/libavtp`）：

```bash
git clone --depth 1 https://gh-proxy.com/https://github.com/AVnu/libavtp.git
```

### 1.2 工具链（复用 AOSP，无需独立 NDK）

| 组件 | 路径 |
|------|------|
| clang 17 | `Android14/prebuilts/clang/host/linux-x86/clang-r487747c/bin/clang` |
| llvm-ar | 同目录 `llvm-ar` |
| NDK sysroot | `Android14/out/soong/ndk/sysroot`（含 `usr/include` 与 `usr/lib/aarch64-linux-android/<api>/`） |
| target | `aarch64-linux-android34`（Android 14 = API 34） |

> **注意**：Soong 生成的 sysroot 不含 C 运行时启动对象（`crtbegin_dynamic.o`/`crtend_android.o` 等），需从 bionic 构建产物 `out/soong/.intermediates/bionic/libc/crt*/android_arm64_armv8-a/` 软链补齐到 `sysroot/usr/lib/aarch64-linux-android/34/`。`build.sh` 已自动处理。

### 1.3 直编静态库（不用 meson）

libavtp 为纯 C 库、无 ALSA 依赖。只编译 AAF 所需的 3 个源文件即可（`avtp.c`/`avtp_aaf.c`/`avtp_stream.c`），避免引入 CRF/CVF/RVF 等无关模块：

```bash
CLANG=$SDK/prebuilts/clang/host/linux-x86/clang-r487747c/bin/clang
AR=$SDK/prebuilts/clang/host/linux-x86/clang-r487747c/bin/llvm-ar
SYSROOT=$SDK/out/soong/ndk/sysroot
CFLAGS="--target=aarch64-linux-android34 --sysroot=$SYSROOT -O2 -fPIC -Ilibavtp/include -Ilibavtp/src"

for f in avtp avtp_aaf avtp_stream; do
  $CLANG $CFLAGS -c libavtp/src/$f.c -o $f.o
done
$AR rcs libavtp.a avtp.o avtp_aaf.o avtp_stream.o   # ≈5.9KB
```

> 产物 `libavtp.a` 静态链接进 `eavb_agent`，设备端无需再推送 `.so`。以上步骤已封装进 `eavb/build.sh`。

---

## 2. `eavb_agent` 架构与接口契约

### 2.1 分层

```plantuml
@startuml eavb_agent-分层
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

package "eavb_agent（native，root）" {
    [AF_PACKET 收发\nEtherType 0x22F0] as PKT
    [libavtp\nAVTP/AF 编解码] as AVTP
    [PCM ring buffer\n（上下行各一）] as RING
}

package "音频源/汇（Android 框架）" {
    [TTS / 音效 / 文件\n（下行 PCM 源）] as SRC
    [第三方 App\n（酷狗等）] as APP3
    [系统播放捕获\nAudioRecord(remote_submix)] as CAP
    [AAudio / AudioTrack\n（可选本地回放）] as AA
    [AudioRecord\n（可选本地录音源）] as AR
}

package "ASR（前向）" {
    [VAD 端点检测] as VAD
    [识别引擎\nRKNN / Sherpa-ONNX] as ASR
}

SRC -down-> RING : 下行 PCM 喂入
APP3 -down-> CAP : 播放
CAP -down-> RING : 第三方 App 混音(48k/16/2ch)
AR -down-> RING : 可选本地录音源
RING -down-> AVTP : 封装流 A
AVTP -down-> PKT : send()
PKT -up-> AVTP : recv()（流 B）
AVTP -up-> RING : 解出 PCM
RING -up-> VAD : 上行 PCM
VAD -up-> ASR : 语音段
RING .right.> AA : 可选本地监听

@enduml
```

### 2.2 命令行接口（已实现）

```text
eavb_agent --talker   --if eth0 --stream-id <hex64> --rate <r> --ch <c> \
           --dst-mac <Jetson_MAC> [--mtt <ms>] [input.pcm|-]   # 下行：发流 A

eavb_agent --listener --if eth0 --stream-id <hex64> --rate <r> --ch <c> \
           [--out out.pcm] [--verbose]                         # 上行：收流 B
```

| 参数 | 说明 |
|------|------|
| `--stream-id` | 64-bit 流标识，支持 `00:00:00:00:00:00:00:02` 或 `0x...` 形式 |
| `--rate` / `--ch` | 采样率 / 声道数；采样率映射为 AAF `nsr` 编码（48k→0x05，16k→0x02） |
| `--dst-mac` | Talker 目的 MAC（Jetson 网口） |
| `--mtt` | Talker 最大传输时间（**微秒 µs**，默认 **500**），用于 `avtp_timestamp = now + MTT`。与 Jetson aaf 插件 `mtt`（纳秒）对应：`mtt_ns = mtt_us × 1000`，默认 500µs ↔ Jetson `mtt 500000` |
| `input.pcm` / `-` | Talker PCM 源（S16_LE 裸流），缺省读 stdin |
| `--out` | Listener PCM 输出文件，缺省写 stdout |
| `--verbose` | 打印收发统计与每 1000 PDU 的丢包计数 |

> 采样格式固定 **S16_LE**（AAF `format = AVTP_AAF_FORMAT_INT_16BIT = 0x04`），与 Jetson 侧 `aaf` 插件一致，故不设 `--fmt`。

### 2.3 数据结构契约（PCM 环形缓冲）

> 遵循 AGENTS.md 铁律：只列结构体契约，不写实现。

```c
struct eavb_pcm_buf {
    int16_t *data;        /* 交织 PCM（S16_LE） */
    size_t   frames;      /* 帧数（每帧 = ch 个采样） */
    uint32_t rate;        /* 采样率 */
    uint8_t  channels;    /* 声道数 */
};
```

### 2.4 接口契约（API 表）

> 下表为**服务化拆分的目标契约**（供后续接入 JNI/AAudio 时参考）。当前 `eavb_agent.c` 为单文件实现：`main()` 解析参数后分发到内部 `run_talker()` / `run_listener()`，逻辑与下表一一对应。

| 函数 | 参数 | 返回值 | 职责 |
|------|------|--------|------|
| `eavb_talker_init` | ifname, stream_id, dst_mac, fmt, rate, ch | handle | 打开 AF_PACKET，初始化 libavtp AAF Talker 会话 |
| `eavb_talker_send` | handle, `eavb_pcm_buf*` | 0/-1 | 按 frames_per_pdu 打包并发送（写 avtp_timestamp + seq_num） |
| `eavb_listener_init` | ifname, stream_id, fmt, rate, ch | handle | 打开 AF_PACKET，绑定 EtherType 0x22F0，初始化 Listener |
| `eavb_listener_recv` | handle, `eavb_pcm_buf*` | 0/-1 | 收帧、校验 stream_id/seq_num、解出 PCM |
| `eavb_listener_close` / `eavb_talker_close` | handle | 0/-1 | 释放会话 |

---

## 3. 关键实现要点

| 要点 | 说明 |
|------|------|
| AF_PACKET 权限 | 需 `CAP_NET_RAW` 或 root；userdebug 下 `su` 运行，或设 SELinux `permissive`/定制域 |
| socket 类型 | `socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_TSN))`，`ETH_P_TSN = 0x22F0`。**用 `SOCK_DGRAM` 而非 `SOCK_RAW`**：内核据 `sockaddr_ll` 自动填充以太帧头，应用层只收发 `struct avtp_stream_pdu`（不含以太头），与官方 `aaf-talker/listener` 示例一致 |
| 收包注册协议 | Talker 仍以 `0x22F0` 注册；**Listener 以 `ETH_P_ALL` 注册**（`socket(..., SOCK_DGRAM, htons(ETH_P_ALL))` + `sll_protocol=ETH_P_ALL`）。实测本机内核只把 `PACKET_OUTGOING`（本机发出帧的副本）投递给 `ETH_P_ALL` 套接字，绑 `0x22F0` 时同机自环收不到；线格式过滤改由用户态按 subtype/stream_id 完成，跨设备收流行为不变。详见[联调指南 §8.1](EAVB-联调与验证指南.md#81-实测发现已处理--待处理) |
| AAF 编解码 | 用 libavtp API：`avtp_aaf_pdu_init()` 初始化（自动置 subtype=AAF、sv=1），`avtp_aaf_pdu_set/get()` 按字段读写（`STREAM_ID`/`SEQ_NUM`/`TIMESTAMP`/`FORMAT`/`NSR`/`CHAN_PER_FRAME`/`BIT_DEPTH`/`STREAM_DATA_LEN`），内部处理大端序与位域 |
| avtp_timestamp | Talker 侧 = `CLOCK_REALTIME` 纳秒 + MTT，取低 32 位（与官方 `calculate_avtp_time()` 一致）。gPTP 硬件时间戳待 P3 接入 |
| seq_num | 8-bit 每帧递增回绕，Listener 检测 gap → 上报丢包（联调用） |
| 与 Android 音频对接 | 下行源用 JNI 从 Java 层 TTS/AudioRecord 取 PCM；上行汇用 JNI 回调或写文件给 ASR |

### 3.1 AAF 线格式（与 Jetson 侧 `aaf` 插件逐字节兼容）

PDU 头 = `sizeof(struct avtp_stream_pdu)` = **24 字节**，随后是 PCM 载荷。以 48k/16/2ch、`stream_id=0xAABBCCDDEEFF0001`、`seq=42` 为例，主机端 `test_libavtp` 实测前 24 字节：

```text
02 81 2a 00 | aa bb cc dd ee ff 00 01 | de ad be ef | 04 50 02 10 | 00 18 00 00
└subtype┘   └      stream_id        ┘ └timestamp┘   └format_spec┘ └packet_info┘
```

- `format_specific`(BE32)=`0x04500210`：format=`0x04`(INT16)、nsr=`0x5`(48k)、chan_per_frame=2、bit_depth=16
- `packet_info`(BE32)=`0x00180000`：stream_data_len=`0x0018`=24 字节（6 帧 × 2ch × 2B）
- 每 PDU 帧数 `FRAMES_PER_PDU = 6`（★D5），Talker 按 `6/rate` 秒 `nanosleep` 定速发送

> 兼容性已由主机端 `eavb/test_libavtp`（gcc + libavtp 源码直编）做 talker→listener 往返 + 线格式断言验证。

---

## 4. gPTP（slave，可选首期）

RK3576 侧作为 gPTP slave。移植 `linuxptp` 的 `ptp4l`（NDK 交叉编译），或先用**软件时钟近似**跑通 AVTP 数据面，再补硬件时间戳：

```bash
# 内核是否支持 PTP 时钟（决定硬件/软件时间戳）
adb shell "ls /sys/class/ptp/ 2>/dev/null"
adb shell "cat /proc/config.gz 2>/dev/null | grep PTP"   # 或 zcat
```

- 无 `/sys/class/ptp/*` → 首期软件时间戳（AVTP 时间戳用 `CLOCK_REALTIME`/单调时钟近似，点对点可工作）；
- 需要更高精度 → 回编译 RK3576 内核，使能 `CONFIG_PTP_1588_CLOCK` 与 stmmac PTP。

---

## 5. 构建、部署与运行

### 5.1 一键构建

```bash
cd eavb
./build.sh        # 编译 libavtp.a + eavb_agent（自动补 crt、静态链接）
```

产物（`eavb/out/`）：

| 文件 | 说明 |
|------|------|
| `libavtp.a` | AAF 静态库（≈5.9KB，含 avtp/avtp_aaf/avtp_stream） |
| `eavb_agent` | aarch64 ELF 可执行（≈18KB，静态链接 libavtp，仅依赖 `libc.so`/`libdl.so`） |

源码：`eavb/eavb_agent/eavb_agent.c`（Talker+Listener）；主机端验证：`eavb/eavb_agent/test_libavtp.c`；测试 PCM：`eavb/test_data/test_48k_stereo.pcm`、`test_16k_mono.pcm`。

### 5.2 部署（需设备 adb 在线）

```bash
./deploy.sh                 # USB adb
./deploy.sh <设备IP>:5555    # 网络 adb
```

`deploy.sh` 完成 `adb wait-for-device` → `push` → `chmod 755` → 试运行打印 usage 验证 ELF 可加载。

### 5.3 运行示例

```bash
# 下行 Talker（RK3576 → Jetson，48k/16/2ch）
adb shell su -c '/data/local/tmp/eavb_agent --talker --if eth0 \
  --stream-id 00:00:00:00:00:00:00:01 --rate 48000 --ch 2 \
  --dst-mac <Jetson_MAC> --mtt 500 /data/local/tmp/test_48k_stereo.pcm'

# 上行 Listener（Jetson → RK3576，16k/16/1ch）
adb shell su -c '/data/local/tmp/eavb_agent --listener --if eth0 \
  --stream-id 00:00:00:00:00:00:00:02 --rate 16000 --ch 1 \
  --out /data/local/tmp/up.pcm --verbose'
```

> 联调步骤（MTT 扫描、30min 双向、ASR 识别率）见 [EAVB-联调与验证指南](EAVB-联调与验证指南.md) P2/P3。

开机自启 / 常驻：注册为 native service（`init.rc`），与 ASR 服务协同（后续接入）。

---

## 6. 下行源：系统播放捕获（remote_submix）最小实现骨架

> 让**酷狗等第三方 App** 的播放音频走 EAVB 到 Jetson：用 `AudioRecord` 打开隐藏音频源
> `REMOTE_SUBMIX`（=8）抓取**系统播放混音**（48k/16/2ch），经 stdout pipe 给 `eavb_agent --talker`。
> 该机制与本仓库 scrcpy 远程桌面转发音频完全一致，已在 RK3576 上验证可行。
> 架构与选型见 [DOC-RK3576 §6](../rk3576/DOC-RK3576-Android软件架构.md#6-下行-pcm-源第三方-app-音频捕获方案-a)。

### 6.1 数据通路

```text
酷狗播放 → AudioFlinger 混音 → AudioRecord(remote_submix, 48k/16/2ch)
        → stdout → eavb_agent --talker ... -  →  AVTP 流 A → Jetson 喇叭
```

### 6.2 权限前提

- `REMOTE_SUBMIX` 捕获需要系统权限 `android.permission.CAPTURE_AUDIO_OUTPUT`（`signature|privileged`），
  普通三方 App 无法声明获取。
- **`shell` uid（`adb shell`）天然持有该权限**，因此用 `app_process` 以 shell uid 运行捕获程序即可，
  无需 root / 无需改 SELinux（与 scrcpy server 同一套路）。
- 量产需收敛为系统/privileged 应用或定制 SELinux 域。

### 6.3 最小实现（Java + app_process）

源码 `eavb/audio_capture/AudioCapture.java`：

```java
package com.eavb.capture;

import android.media.AudioFormat;
import android.media.AudioRecord;
import java.io.OutputStream;

public class AudioCapture {
    // 隐藏常量：MediaRecorder.AudioSource.REMOTE_SUBMIX = 8
    private static final int SOURCE_REMOTE_SUBMIX = 8;
    private static final int RATE = 48000;
    private static final int CH   = AudioFormat.CHANNEL_IN_STEREO;   // 2ch
    private static final int FMT  = AudioFormat.ENCODING_PCM_16BIT; // S16_LE

    public static void main(String[] args) throws Exception {
        int minBuf = AudioRecord.getMinBufferSize(RATE, CH, FMT);
        int bufSize = Math.max(minBuf, 4096);
        AudioRecord rec = new AudioRecord(SOURCE_REMOTE_SUBMIX, RATE, CH, FMT, bufSize);
        if (rec.getState() != AudioRecord.STATE_INITIALIZED) {
            System.err.println("AudioRecord init failed (missing CAPTURE_AUDIO_OUTPUT?)");
            System.exit(1);
        }
        byte[] buf = new byte[bufSize];
        OutputStream out = System.out;
        rec.startRecording();
        try {
            while (!Thread.currentThread().isInterrupted()) {
                int n = rec.read(buf, 0, buf.length);
                if (n > 0) out.write(buf, 0, n);   // 裸 S16_LE 交织 PCM → stdout
            }
        } finally {
            rec.stop();
            rec.release();
        }
    }
}
```

> 抓到的是系统混音（已由 AudioFlinger 重采样到 ES8388 native rate 48k），与流 A（★D3）零转码匹配，直接喂 Talker。

### 6.4 编译与运行

```bash
# 1) 编译 class → dex（需 Android SDK 的 android.jar 与 build-tools/d8）
ANDROID_JAR=$ANDROID_HOME/platforms/android-34/android.jar
mkdir -p out
javac -bootclasspath $ANDROID_JAR -d out AudioCapture.java
$ANDROID_HOME/build-tools/<ver>/d8 --output out/ out/com/eavb/capture/AudioCapture.class

# 2) 推送
adb push out/classes.dex /data/local/tmp/capture.dex
```

> 两端各在独立 `adb shell` 时，主机侧 `|` 会被本地 shell 切断。稳妥做法是把捕获与 `eavb_agent`
> 在**设备端**串成一条管道，写成 wrapper 脚本 push 到设备运行。

设备端单条管道（推荐）——`run_capture.sh`：

```bash
#!/system/bin/sh
CLASSPATH=/data/local/tmp/capture.dex app_process / com.eavb.capture.AudioCapture \
  | /data/local/tmp/eavb_agent --talker --if eth0 \
      --stream-id 00:00:00:00:00:00:00:01 --rate 48000 --ch 2 \
      --dst-mac "$1" --mtt 500 -
```

```bash
adb push run_capture.sh /data/local/tmp/ && adb shell chmod 755 /data/local/tmp/run_capture.sh
adb shell su -c '/data/local/tmp/run_capture.sh <Jetson_MAC>'
```

### 6.5 验证

1. RK3576 上用酷狗播放音乐；
2. 运行捕获管道，Jetson 侧 `aaf_listener` 应出声；
3. `adb shell tcpdump -i eth0 ether proto 0x22f0` 确认流 A 持续发送；
4. 若 Jetson 无声：核对 `--dst-mac` / `stream_id` 与 Jetson 侧一致（见 [联调指南 P2](EAVB-联调与验证指南.md)）。

### 6.6 注意事项

1. **本地与 Jetson 同时响**：`remote_submix` 抓的是送本地喇叭的混音，默认本地喇叭也响。只想 Jetson 响：
   调小本地音量，或把默认输出路由到静音 / null 设备（`AudioManager` 或 audio policy）。
2. **gPTP 先跑通**：音乐对抖动敏感，先完成 [EAVB-DESIGN §7 分期计划](EAVB-DESIGN-可行性分析与总体架构.md) P1，再叠加音乐流。
3. **抓的是全量混音**：含所有正在播放的 App 与系统音效。需单 App 隔离时评估 `AudioPlaybackCapture`（API 29，需目标 App 允许被捕获，酷狗可能关闭）。
4. **buffer 欠载**：`eavb_agent` Talker 按 6 帧/PDU 定速消费；若捕获端读得慢会阻塞 stdin，靠 `AudioRecord` 内部缓冲与 pipe 缓冲吸收，必要时调大 `bufSize`。

---

## 7. ASR 接入点（前向）

> **前向规划，当前未实现**：后续给 `eavb_agent --listener` 增加 `--asr <engine>` 分支，把上行 PCM 送入 VAD → 识别引擎。现阶段 Listener 仅输出 PCM 文件/stdout，可先以 `--out up.pcm` 落盘后离线验证识别率。设计契约见 [EAVB-DESIGN §5](EAVB-DESIGN-可行性分析与总体架构.md#5-asr-前向兼容设计)。

| 引擎候选 | 运行后端 | 说明 |
|---------|---------|------|
| Sherpa-ONNX | RKNN / CPU | 轻量，支持流式，适合嵌入式 |
| Whisper（small/tiny） | RKLLM / onnxruntime | 精度高、延迟略大 |
| FunASR / Paraformer | RKNN | 中文友好，流式 Paraformer |

> 输入统一为 **16kHz/16bit/1ch PCM**（★D3），VAD 过滤静音后送识别，输出文本。

---

## 8. 常见问题

| 现象 | 原因 | 处理 |
|------|------|------|
| `socket(AF_PACKET)` 权限拒绝 | 无 CAP_NET_RAW | `su` 运行，或 SELinux 放行 |
| 收不到帧 | EtherType/接口/stream_id 不匹配 | `tcpdump -i eth0 ether proto 0x22f0` 核对 |
| 识别率差 | 输入非 16k 单声道 | 核对上行音频参数（★D3） |
| gPTP 无 slave 状态 | 内核无 PTP | 软件时间戳降级 |
| `AudioRecord init failed` / 抓到全是静音 | 缺 `CAPTURE_AUDIO_OUTPUT`，或当前无 App 播放 | 以 `adb shell`（shell uid）运行 `app_process`；确认 RK3576 上有 App 正在播放（酷狗等） |

---

## 9. 参考

- libavtp：https://github.com/AVnu/libavtp （沙箱内经 `https://gh-proxy.com/` 镜像克隆）
- 本侧源码与脚本：`eavb/eavb_agent/`、`eavb/build.sh`、`eavb/deploy.sh`、`eavb/libavtp/`
- 官方示例参考：`eavb/libavtp/examples/aaf-talker.c`、`aaf-listener.c`、`common.c`
- Android NDK 交叉编译：https://developer.android.com/ndk
- Android 官方音频架构（AudioFlinger / AudioPolicyService / Audio HAL 分层）：https://source.android.com/docs/core/audio
- 编译环境：`../rk3576/GUIDE03-RK3576-Android14-Docker编译指南.md`
