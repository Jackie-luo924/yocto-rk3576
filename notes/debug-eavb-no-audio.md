# debug-eavb-no-audio

## 症状
- RK3576(192.168.0.70 管理 / 192.168.1.2 数据) 用酷狗播放音乐
- Jetson Nano(192.168.0.69 管理 / 192.168.1.1 数据) 端无声

## 环境
- RK3576: Android 14, kernel 6.1.99, root via key `android-docker/ssh-build/rk3576_ssh`
- Jetson: Ubuntu L4T r32.7.6, root@192.168.0.69, 数据口 enp1s0=192.168.1.1
- 证据目录: /tmp/trae-debug/eavb-no-audio

## 假设
| # | 假设 | 状态 |
|---|------|------|
| H1 | RK 侧没有 AVTP Talker，酷狗音频只走本地 speaker，未进入 eAVB | CONFIRMED |
| H2 | Jetson 侧 AAF Listener 未运行 | CONFIRMED |
| H3 | 网络/接口错配：Jetson 配置写 eth0，实际 enp1s0；RK 数据面设计绑 eth0 但 eth0 无 carrier | CONFIRMED |
| H4 | VLAN/封装不一致：Jetson 用 VLAN10(PCP2)，RK 发 untagged ETH_P_TSN | 部分（当前两端均 untagged，VLAN 未启用，暂不影响） |
| H5 | 采样字节序不一致：GStreamer AAF 按 S16BE，RK libavtp agent 写 S16LE | 需注意（gst depay 会误解；Python/aaf 插件按 S16LE 正常） |
| H6 | 多播 MAC 91:e0:f0:00:00:00 未加入，内核丢弃 AVTP 帧 | CONFIRMED |
| H7 | GStreamer avtp 元素(avtpsrc/avtpsink)在本机不可用 | CONFIRMED |

## 证据

### E0 拓扑与接口
- RK: eth0 carrier=0（未插/对端未上电），eth1 carrier=1；eth0+eth1 均在 br0(192.168.1.2/24)。Jetson 实际经 eth1 可达。
- Jetson: enp1s0=192.168.1.1/24（数据面），wlan0=192.168.0.69（管理面）。
- 设计脚本/hosts 期望 RK 数据面绑 **eth0**，与实际载波在 eth1 **不一致**。

### E1 RK 侧没有任何 Talker
- `ps -A | grep -E 'eavb|avtp|aaf'` → 空
- `/data/local/tmp` 初始为空；无 aaf ALSA 插件、无 libavtp、无 init eavb service 运行（仅 bridge-setup 跑过、ptp4l 默认禁用）
- AudioFlinger: `AudioOut_D` 48000/16bit/stereo，2 条 active track，路由 `speaker` → **酷狗音频只到本地扬声器，未进入 eAVB**
- 声卡：card1 rockchip-es8388（speaker）；无 loopback 控件；有 audio.r_submix

### E2 Jetson 侧无可用 Listener
- 运行进程无 avtp/aaf/ptp4l；`/etc/asound.conf` 为 NVIDIA 原厂（无 pcm.aaf_*）
- **无 `libasound_module_pcm_aaf.so`**（libavtp ALSA 插件未安装）
- 机上仅有 GStreamer 脚本 `/usr/bin/eavb-audio-rx.sh`、`eavb-audio-tx.sh`，但：
  - `avtpsrc` 正确属性是 **ifname**，脚本用 `iface=` → 报错
  - `avtpsrc` **没有** `stream-id` 属性 → 报错
  - `avtpsink` 正确属性是 **address**，脚本用 `dst-mac=` → 报错
  - `avtpaafpay` **没有** `frames-per-packet` 属性 → 报错
  - 脚本硬编码 `eth0`，实际接口 `enp1s0`

### E3 GStreamer avtp 元素在本机不可用
- `avtpsrc`（ifname=enp1s0）收不到任何 buffer（identity 无输出）
- `avtpsink` → state change failed（gstbasesink.c:5878）

### E4 组播 MAC 过滤
- 未加入 91:e0:f0:00:00:00 时：ETH_P_ALL 仅见 13 个背景帧、AVTP 命中 0；tcpdump 因 promisc 可见
- `ip maddr add 91:e0:f0:00:00:00 dev enp1s0` 后：AVTP 命中 17328 → **必须加入多播 MAC**（avtpsrc 自身也会加入）

### E5 链路/编码已打通（受控验证）
- RK `eavb_agent --talker --if br0 --stream-id 0x..01 --rate 48000 --ch 2 --dst-mac 91:E0:F0:00:00:00`
- Jetson Python AF_PACKET(0x22f0) 收到：`02 81 <seq> 00 | stream_id | ts | 04 50 02 10 | 00 18 00 00`，data_len=24（6 帧×2ch×2B）
- 接收 PCM 首 16B 与发送端**逐字节一致**（S16LE 直拷贝）；5s 仅收 726240/960000 B（Python 8000 pkt/s 丢包 ~24%，非协议问题）

## 结论（待收敛）
- **直接根因**：RK 侧不存在把酷狗系统音频送入 eAVB 的 Talker → 无数据发出。
- **次生问题**：Jetson 侧接收栈不可用（gst 元素故障 / aaf 插件缺失 / 脚本属性错误）+ 多播未加入 + 接口名错配 + 路由未确认。
- 链路与 AAF 编码本身正确，不受影响。

---

## 方法2 实现与验证（已完成）

### 设计
- 在 `tinyalsa_hal` 内新增 eAVB 输出：`avtp_out.c/.h`（AF_PACKET + ETH_P_TSN + libavtp AAF 组包 + 48kHz 实时节流）。
- HAL 通过 `address == "eavb"` 识别该输出（`AUDIO_DEVICE_OUT_BUS`），完全绕过 ALSA。
- policy 新增 `eavb output` mixPort / `Eavb Out` devicePort（`AUDIO_DEVICE_OUT_BUS`, address=eavb）/ route，并将其设为 `defaultOutputDevice`；同时从 `attachedDevices` 移除 `Speaker`（仅 eAVB 输出，本地扬声器静音）。
- 实际生效的是 `/vendor/etc/audio_policy_configuration_multihal.xml`（`Config source` 可确认），两份 XML 均已修改。

### 代码位置
- `Android14/hardware/rockchip/audio/tinyalsa_hal/avtp_out.c/.h`（新增）
- `.../tinyalsa_hal/avtp/`（内嵌 libavtp：avtp.c / avtp_stream.c / avtp_aaf.c + 头文件）
- `.../tinyalsa_hal/audio_hw.c`：`adev_open_output_stream()` 识别 address、`start_output_stream()` 跳过 ALSA、`out_write()` 转发、`do_out_standby()` 关闭
- `.../tinyalsa_hal/audio_hw.h`：`OUTPUT_EAVB` + `is_eavb`/`eavb` 字段
- `.../tinyalsa_hal/Android.mk`：加入新源文件与 include
- `device/rockchip/common/audio_policy_configuration{,multihal}.xml`

### 关键坑（调试中确认）
1. **AF_PACKET 需要 CAP_NET_RAW**：真正的 HAL 宿主进程是 `android.hardware.audio.service`（不是 audioserver）。已在 `hardware/interfaces/audio/common/all-versions/default/service/android.hardware.audio.service.rc` 增加 `NET_RAW`，重启后 `CapEff` 含 bit13。
2. **EMSGSIZE（Message too long）**：AVTP 帧不能超过 MTU，单包负载改为 240 帧（960B，+24B 头 < 1500）。
3. **RK 引擎忽略 defaultOutputDevice**：`enginedefault/src/Engine.cpp` 的 STRATEGY_MEDIA 按 固定优先级选择（…→SPEAKER），只有 `devices` 为空才回落默认设备。因此必须从 `attachedDevices` 移除 `Speaker`，默认设备才会生效。
4. **HAL 运行在 vendor.audio.service**，rc 的 capabilities 需要重启（`setprop ctl.restart vendor.audio-hal` 可保留新能力，因为 rc 在开机时已加载）。
5. 推送方式：`adb disable-verity` + `adb remount`（overlayfs），直接推 `.so` / policy / rc，重启保留（overlay upper 在 /data）。

### 验证结果
- RK：`eavb_out: eAVB AAF talker started`，18s 发送 0 错误。
- Jetson：`eavb-rx.service`（systemd，Python 收 AAF → `aplay -D plughw:1,0`）收到 4061 包 / 3,898,560B，扬声器出声。
- 媒体音量：STREAM_MUSIC 的 bus 索引需 >0（已设为 15）。

