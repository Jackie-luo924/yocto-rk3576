# EAVB-Jetson侧部署指南 — gPTP(GM) + libavtp/aaf ALSA 插件 + PipeWire

> Jetson（Yocto/L4T）侧部署：作为 gPTP Grandmaster 与 AVTP Talker（上行录音）/ Listener（下行播放）。
> 本文档不改动 Jetson 现有 ES8388 + PipeWire 音频栈，只在其上**新增 AVTP 网络端点**。

| 项目 | 内容 |
|------|------|
| 文档版本 | v0.1 |
| 日期 | 2026-11-16 |
| 状态 | ✅ 指南 |
| 适用板卡 | Jetson Nano B01/B02（Yocto/L4T，ES8388 + PipeWire 已 bring-up） |
| 上级文档 | [EAVB-DESIGN-可行性分析与总体架构](EAVB-DESIGN-可行性分析与总体架构.md) |
| 关联文档 | [EAVB-RK3576侧部署指南](EAVB-RK3576侧部署指南.md)、[EAVB-联调与验证指南](EAVB-联调与验证指南.md) |

---

## 0. 前提与目标

| 前提 | 状态 |
|------|------|
| Jetson 音频栈（ES8388 codec + PipeWire/WirePlumber）已 bring-up | 已完成（见 Audio-SFAD） |
| 以太网口可 ping 通 RK3576 | 待确认（P0） |
| 内核支持 PTP 时钟（`/sys/class/ptp/ptp*` 存在） | 待确认（P1） |

目标：让 Jetson 侧对外暴露两个 ALSA 端点——
- `aaf_talker`：把 ES8388 麦克风录音封装成 AVTP 流 B（16k/16/1ch）发给 RK3576；
- `aaf_listener`：接收 RK3576 的 AVTP 流 A（48k/16/2ch），交给 PipeWire 混音后从喇叭出声。

---

## 1. 安装依赖

```bash
# 时钟同步
sudo apt install -y linuxptp        # 含 ptp4l / phc2sys

# 编译 libavtp（含 aaf ALSA 插件）依赖
sudo apt install -y git meson ninja-build \
  libasound2-dev libssl-dev pkg-config
```

> 若发行版无 `linuxptp` 包，源码构建：`git clone https://github.com/richardcochran/linuxptp && make && sudo make install`。

---

## 2. gPTP 时钟同步（Grandmaster）

### 2.1 确认 PTP 时钟存在

```bash
ls -l /sys/class/ptp/            # 期望看到 ptp0（eqos/stmmac MAC 的 PTP 时钟）
ethtool -T eth0 | grep -i ptp     # 看 PTP Hardware Clock 序号与能力
```

- 有 `PTP Hardware Clock` → 走硬件时间戳；
- 无 → 走软件时间戳（`time_stamping software`），点对点下足够（★D2 备注）。

### 2.2 GM 配置 `/etc/ptp4l.conf`

```text
[global]
gmCapable               1
priority1               128
priority2               128
domainNumber            0
slaveOnly               0
twoStepFlag             1
logAnnounceInterval     1
syncReceiptTimeout      3
neighborPropDelayThresh 800
min_neighbor_prop_delay -20000000
network_transport       L2
delay_mechanism         P2P
time_stamping           hardware      # 无硬件时间戳则改 software

[eth0]
```

### 2.3 启动 GM

```bash
sudo ptp4l -i eth0 -f /etc/ptp4l.conf -m
# 观察日志出现 "selected best master clock" 且进入 MASTER 状态
```

> GM 先于 RK3576 启动；RK3576 slave 侧启动后，GM 日志出现对端同步请求即算握手成功。

---

## 3. 编译 libavtp 与 aaf ALSA 插件

```bash
git clone https://github.com/AVnu/libavtp.git
cd libavtp
meson build -Dprefix=/usr
ninja -C build
sudo ninja -C build install
```

安装产物：

| 产物 | 路径 | 用途 |
|------|------|------|
| `libavtp.so` | `/usr/lib/` | AVTP 编解码库 |
| `libasound_module_pcm_aaf.so` | `/usr/lib/alsa-lib/` | aaf ALSA 插件（Talker/Listener） |

验证插件被 ALSA 识别：

```bash
cat /proc/asound/modules        # 或
ls /usr/lib/alsa-lib/ | grep aaf
```

---

## 4. ALSA 配置（aaf 端点）

### 4.1 `/etc/asound.conf`

```text
# ============ 下行：Listener（收 RK3576 流 A，48k/16/2ch）============
pcm.aaf_listener {
    type aaf
    ifname eth0
    streamid 00:00:00:00:00:00:00:01
    prio 3
    mtt 500000
    time_uncertainty 200000
    frames_per_pdu 6
    format S16_LE
    channels 2
    rate 48000
}

# ============ 上行：Talker（发流 B 给 RK3576，16k/16/1ch）============
pcm.aaf_talker {
    type aaf
    ifname eth0
    addr <RK3576_MAC>          # 目的 MAC（点对点单播）
    streamid 00:00:00:00:00:00:00:02
    prio 3
    mtt 500000
    time_uncertainty 200000
    frames_per_pdu 6
    format S16_LE
    channels 1
    rate 16000
}
```

> 关键参数语义与最新默认值以 libavtp `plugins/alsa` 的 README 为准；`streamid` 须与 RK3576 侧一致（流 A 用 `..:0001`，流 B 用 `..:0002`）。
> `addr`（Talker 目的 MAC）用 `ip link show eth0 | grep ether` 查 RK3576 的 MAC；Listener 依据 `streamid` 过滤，无需 `addr`。
> **MTT 单位对齐**：aaf 插件 `mtt` 单位为**纳秒**（`500000` = 500µs），`time_uncertainty` 同为纳秒。RK3576 侧 `eavb_agent --mtt` 单位为**微秒**（默认 `500` = 500µs），二者换算 `mtt_ns = mtt_us × 1000`。**下行时 RK 为 Talker**，其 `--mtt` 须与本侧 Listener `mtt` 协调——默认两端均为 500µs（本侧 `mtt 500000` ↔ RK `--mtt 500`）；扫描调优时按相同物理量同步调整，勿直接照抄数值。

### 4.2 验证 ALSA 端点可见

```bash
aplay -L | grep aaf     # 应出现 aaf_talker（用于播放，走 Talker）
arecord -L | grep aaf   # 应出现 aaf_listener（用于录音，走 Listener）
```

> 注意方向：**播放类**（`aplay`）用 Talker 端点，**录音类**（`arecord`）用 Listener 端点，与 §4.1 的命名反直觉，需按语义核对。

---

## 5. PipeWire 路由（把 AVTP 端点并入本地音频图）

### 5.1 下行（流 A → 喇叭）

`aaf_listener` 表现为 PipeWire 中的一个**播放 node**，将其链接到 ES8388 sink：

```bash
# 用 wpctl 查看 node 并链接（node id 以实际为准）
wpctl status
pw-link aaf_listener:playback_1 <es8388_sink>:playback_1
```

或用 WirePlumber 策略脚本固定路由（对齐 Audio-SFAD ★D9 的"固定路由至 ES8388"思路）。

### 5.2 上行（麦克风 → 流 B）

`aaf_talker` 表现为一个**录音 node**，把 ES8388 麦克风 source 链接过去：

```bash
pw-link <es8388_mic>:capture_1 aaf_talker:capture_1
```

---

## 6. 快速自测

```bash
# 下行：把本地 WAV 经流 A 发给 RK3576（RK3576 侧 Listener 收）
aplay -D aaf_talker test_48k_stereo.wav

# 上行：从 aaf_listener 收 RK3576 流 A 并本地放（反向验证用）
arecord -D aaf_listener -f S16_LE -c 2 -r 48000 out.wav

# 录音→AVTP 上行（把 ES8388 MIC 录下经流 B 发出）
arecord -D aaf_talker -f S16_LE -c 1 -r 16000 mic.pcm
```

> 首期无硬件时间戳/无 gPTP 完全就绪时，可先做 **RTP/UDP 过渡验证**（P0）：`gst-launch-1.0` 或 `socat` 裸发 PCM，确认链路通，再切 AVTP。

---

## 7. 常见问题

| 现象 | 原因 | 处理 |
|------|------|------|
| `aplay -L` 无 aaf | 插件未装到 alsa-lib 搜索路径 | 确认 `libasound_module_pcm_aaf.so` 位置，或设 `ALSA_PLUGIN_DIR` |
| `ptp4l` 无 MASTER | GM 配置/网口未 up | 先 `ip link set eth0 up`，检查 `gmCapable 1` |
| 收不到流 | stream_id / 目的 MAC 不匹配 | 核对 RK3576 侧 stream_id 与 MAC |
| 爆音 | frames_per_pdu / mtt 不合理或丢包 | 调整 jitter buffer；tcpdump 看丢包 |
| 无硬件时间戳 | 内核未开 PTP | 暂用 `time_stamping software` |

---

## 8. 参考

- libavtp ALSA 插件：https://github.com/AVnu/libavtp（`plugins/alsa/`）
- linuxptp 配置：`ptp4l(8)` / 项目 README
- 音频域权威：`yocto-jetson/docs/SWOAD/Audio-SFAD/Audio-SFAD.md`
