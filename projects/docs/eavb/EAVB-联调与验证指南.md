# EAVB-联调与验证指南 — 分阶段联调 / 时延与质量验证 / 排障

> 覆盖从"网络连通"到"全双工 + ASR"的逐阶段验收方法，对齐 [EAVB-DESIGN §7 分期计划](EAVB-DESIGN-可行性分析与总体架构.md#7-分期计划)。

| 项目 | 内容 |
|------|------|
| 文档版本 | v0.2 |
| 日期 | 2026-11-23 |
| 状态 | ✅ 指南 |
| 上级文档 | [EAVB-DESIGN-可行性分析与总体架构](EAVB-DESIGN-可行性分析与总体架构.md) |
| 关联文档 | [EAVB-Jetson侧部署指南](EAVB-Jetson侧部署指南.md)、[EAVB-RK3576侧部署指南](EAVB-RK3576侧部署指南.md) |

---

## 0. 网络拓扑与物理连接

```
RK3576 ────────（网线，点对点 / 经交换机）──────── Jetson
  192.168.x.2                                          192.168.x.1
```

| 项 | 检查 |
|----|------|
| 直连 | 网线连接两端以太网口，配同一网段静态 IP（如 `192.168.10.2` / `192.168.10.1`） |
| 连通 | 两端互 `ping` 通 |
| 记录 | 记录两端 MAC（`ip link show eth0 \| grep ether`），Talker 需要目的 MAC |

---

## 1. P0 网络连通 + RTP/UDP 过渡验证

```bash
# Jetson 侧抓 AVTP/RTP 报文
sudo tcpdump -i eth0 -e ether proto 0x22f0
sudo tcpdump -i eth0 udp port 5004        # RTP 过渡

# 过渡方案：socat 裸发 PCM 验证链路
# Jetson 发：arecord -f S16_LE -c 1 -r 16000 | socat - UDP4-DATAGRAM:192.168.10.2:5004
# RK3576 收：socat UDP4-RECV:5004 - > up.pcm
```

**验收**：RK3576 收到的 `up.pcm` 与 Jetson 录音内容一致，`tcpdump` 可见报文。此阶段只证明"PCM 能在两端互通"。

---

## 2. P1 gPTP 同步

```bash
# Jetson（GM）先起
sudo ptp4l -i eth0 -f /etc/ptp4l.conf -m | tee ptp_gm.log

# RK3576（slave）后起
su -c 'ptp4l -i eth0 -s -m' | tee ptp_slave.log
```

**验收**：

| 判据 | 期望 |
|------|------|
| GM 日志 | `selected best master clock` + `MASTER` |
| slave 日志 | 进入 `SLAVE` 状态 |
| offset | 硬件时间戳 < 1µs；软件时间戳 < 100µs |

---

## 3. P2 下行流 A（RK3576 → Jetson 播放）

```bash
# RK3576 侧（Talker）
adb shell su -c '/data/local/tmp/eavb_agent --talker --if eth0 \
  --stream-id 00:00:00:00:00:00:00:01 --rate 48000 --ch 2 \
  --dst-mac <Jetson_MAC> < /data/local/tmp/test_48k_stereo.pcm'

# Jetson 侧（Listener，经 PipeWire 出喇叭）
aplay -D aaf_listener -f S16_LE -c 2 -r 48000
# 或先落地文件核对：
arecord -D aaf_listener -f S16_LE -c 2 -r 48000 down.wav
```

**验收**：Jetson 喇叭播出 RK3576 的音频；`down.wav` 波形与源文件一致，无爆音/断续。

---

## 4. P3 上行流 B（Jetson → RK3576 录音）

```bash
# Jetson 侧（Talker，ES8388 MIC）
arecord -D aaf_talker -f S16_LE -c 1 -r 16000

# RK3576 侧（Listener）
adb shell su -c '/data/local/tmp/eavb_agent --listener --if eth0 \
  --stream-id 00:00:00:00:00:00:00:02 --rate 16000 --ch 1 --out /data/local/tmp/up.pcm'
adb pull /data/local/tmp/up.pcm .
```

**验收**：`up.pcm` 为 16k/16/1ch 录音，内容与 Jetson 麦克风拾音一致。

---

## 5. P4 全双工 + ASR

```bash
# 同时运行 P2（下行）与 P3（上行）
# ASR 接入：
adb shell su -c '/data/local/tmp/eavb_agent --listener --if eth0 \
  --stream-id 00:00:00:00:00:00:00:02 --rate 16000 --ch 1 --asr sherpa-onnx'
```

**验收**：双向同时工作互不干扰；对 Jetson 麦克风说话，RK3576 侧 ASR 输出正确文本。

---

## 6. 时延与质量测量

| 指标 | 方法 | 参考目标 |
|------|------|---------|
| 端到端时延 | 下行：RK3576 发声 → Jetson 喇叭出声（示波器/录音比对） | < 10ms（含 MTT buffer） |
| 丢包 | `tcpdump` 统计 seq_num gap / 丢帧 | 直连 ≈ 0 |
| 时钟 offset | `ptp4l` 日志 | 硬时戳 < 1µs |
| ASR 识别率 | 标准测试集 | 按引擎基线 |

---

## 7. 排障速查表

| 现象 | 定位方向 | 处理 |
|------|---------|------|
| 两端 ping 不通 | 网段/IP/网口 | 核对静态 IP 与网口 up |
| `tcpdump` 无 AVTP 帧 | EtherType/接口 | 确认 `0x22f0`、网口名 |
| 有帧无音频 | stream_id 不匹配 | 核对两端 stream_id 一致 |
| 爆音/断续 | MTT / frames_per_pdu / 丢包 | 增大 jitter buffer，查丢包 |
| ptp4l 无 SLAVE | 内核 PTP / 网口 | 软件时间戳降级或开内核配置 |
| RK3576 权限拒绝 | CAP_NET_RAW / SELinux | `su` 运行 / 放行 SELinux |
| ASR 识别差 | 采样率/声道 | 确认 16k/16/1ch（★D3） |

---

## 8. RK3576 数据面实测记录（单机自环，2026-11-23）

> 环境：RK3576（`rk3576_u` userdebug，kernel 6.1.99，SELinux=Permissive，root 经 dropbear SSH 登录）；
> `eavb_agent` 新版 aarch64 静态链接 libavtp；未部署 gPTP；Jetson 仅 ping 通（22 端口拒连，无法远程驱动）。
> 自环方法：同一网口 `eth1` 上 talker 发广播 MAC `ff:ff:ff:ff:ff:ff`，listener 同网口收（内核对发出帧回送 `PACKET_OUTGOING` 副本）。

| 用例 | 源 | PDU / 丢包 | 落盘比对（listener → 文件） |
|------|----|-----------|------------------------------|
| 48k/16/2ch，合成音 3.00s | `test_48k_stereo.pcm` | 24000 / 0 | 573440B 与源同前缀 md5 一致 |
| 48k/16/2ch，ES8388 真实拾音 3.07s | `mic48.pcm` | 24576 / 0 | 585728B 与源同前缀 md5 一致 |
| 16k/16/1ch（上行流 B 格式），真实拾音 3.07s | `mic16.pcm` | 8192 / 0 | 94208B 与源同前缀 md5 一致 |
| 30s 持续 16k/16/1ch | `long16.pcm`（10×循环） | 81920 / 0 | 978944B 与源同前缀 md5 一致 |

结论：**AAF 编解码 + AF_PACKET 收发 + 落盘链路在 RK3576 侧成立**，线格式与 [RK3576 部署指南 §3.1](EAVB-RK3576侧部署指南.md#31-aaf-线格式与-jetson-侧-aaf-插件逐字节兼容) 一致；跨设备 P3（Jetson MIC → RK3576 `up.pcm`）待 Jetson 可访问后补测。

### 8.1 实测发现（已处理 / 待处理）

| # | 发现 | 影响 | 处理 |
|---|------|------|------|
| 1 | 本机内核只把 `PACKET_OUTGOING` 副本投递给以 `ETH_P_ALL` 注册的 AF_PACKET 套接字；listener 绑 `0x22F0` 时同机自环 0 包 | 仅影响单机自测/回环，跨设备收流不受影响 | `eavb_agent` listener 改为 `SOCK_DGRAM + ETH_P_ALL` 注册，线格式过滤仍按 subtype/stream_id 在用户态完成 |
| 2 | listener 用 `FILE*` 缓冲写盘，进程被 `kill -9` 时尾部最多约 4KB 未落盘（上表 `rx_size` 比源少 2560/4096B 即此原因） | 长期录音/异常退出会丢尾包 | 待处理：周期性 `fflush()` 或处理 SIGTERM/SIGINT 后关闭 |
| 3 | talker 以 per-PDU `nanosleep` 定速，系统调用开销使实际发速低于实时：16k 源 30s 实发 41s（≈1.37×），48k 源 3s 实发 5s（≈1.7×） | 持续下行会欠载，Jetson 侧 jitter buffer 迟早 underrun | 待处理：改用绝对时钟 deadline（`clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)`）或批量发送 |
| 4 | 16k/1ch 直接 `tinycap -r 16000 -c 1` 采集电平偏低（peak 1961，RMS −57.2 dBFS，能量集中在前 0.6s）；48k/2ch 正常（peak 5562，RMS −29 dBFS） | ASR 识别率会受影响 | 采集侧问题，与 AVTP 通路无关：调 ES8388 增益/`tinymix`，或采 48k/2ch 后重采样为 16k/1ch |
| 5 | 未部署 gPTP，自环不依赖时钟同步 | 跨设备呈现时间戳（MTT 500µs）在两端时钟有偏差时会抖 | P1 按计划后续补 `ptp4l`；跨设备联调前至少确认两端时钟偏差 |

### 8.2 复现命令（设备内，root）

```bash
cd /data/local/tmp
# 16k/1ch 上行格式：真实拾音 → AVTP → 落盘
tinycap mic16.wav -D 1 -d 0 -c 1 -r 16000 -b 16 -T 3
dd if=mic16.wav of=mic16.pcm bs=44 skip=1

./eavb_agent --listener --if eth1 --stream-id 00:00:00:00:00:00:00:02 \
  --rate 16000 --ch 1 --out up16.pcm --verbose &
./eavb_agent --talker --if eth1 --stream-id 00:00:00:00:00:00:00:02 \
  --rate 16000 --ch 1 --dst-mac ff:ff:ff:ff:ff:ff --mtt 500 mic16.pcm
kill -9 %1
md5sum up16.pcm; head -c $(stat -c %s up16.pcm) mic16.pcm | md5sum   # 两者应一致
```

### 8.3 跨设备 P3 待办（需 Jetson 可访问）

RK3576 侧（本机 MAC `fa:d2:64:e8:06:29`，`br0=192.168.1.2`）：

```bash
./eavb_agent --listener --if br0 --stream-id 00:00:00:00:00:00:00:02 \
  --rate 16000 --ch 1 --out /data/local/tmp/up_jetson.pcm --verbose
```

Jetson 侧（需先按其指南部署 `aaf` ALSA 插件）：

```bash
arecord -D aaf_talker -f S16_LE -c 1 -r 16000 | aplay -D default   # 或按 P3 指南作为 Talker 发送
```

> 现状阻塞：Jetson `192.168.1.1` ping 通（3.1ms）但 22 端口拒连，需在 Jetson 侧开启 SSH 或现场手动执行。

---

## 9. 参考

- [EAVB-DESIGN §7 分期计划](EAVB-DESIGN-可行性分析与总体架构.md#7-分期计划)
- [EAVB-Jetson侧部署指南 §6 快速自测](EAVB-Jetson侧部署指南.md#6-快速自测)
- [EAVB-RK3576侧部署指南 §6 ASR 接入](EAVB-RK3576侧部署指南.md#6-asr-接入点（前向）)
