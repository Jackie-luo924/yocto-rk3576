# PLAN04 — RK3576 自研远程安卓桌面 APP 可行性分析

> 目标：论证"自研一款远程安卓桌面 APP，让手机/平板像操作另一台安卓手机一样操控 RK3576 小车机器人"这件事是否可行、
> 该怎么做、投入多大、有什么坑。本文是产品级技术可行性论证，不是实现细节手册。

| 项目 | 内容 |
|------|------|
| 文档版本 | v1.0 |
| 日期 | 2026-11-23 |
| 状态 | 可行性分析（待产品/技术评审） |
| 目标板卡 | RK3576（IDO-EVB7608-V1，Android 14，无物理显示） |
| 上级文档 | [PLAN03 无显示 5G 远程桌面](PLAN03-RK3576-无显示5G远程桌面设计.md)、[`../README.md`](../README.md) |
| 关联文档 | [GUIDE08 远程桌面 Windows 侧交接](../rk3576/GUIDE08-RK3576-远程桌面-Windows侧交接.md)、[PLAN01 局域网拓扑](PLAN01-RK3576-三设备局域网拓扑设计.md)、[PLAN02 5G WAN](PLAN02-RK3576-4G5G-WAN网关设计.md) |
| 图表语言 | PlantUML |

---

## 0. 结论先行（TL;DR）

**可行，而且强烈建议自研；但"自研"的正确姿势不是从零造远程桌面协议，而是 fork scrcpy 的 server 端（Apache 2.0 协议，允许商用与再分发），把产品化投入放在"控制端 APP + 设备管理 + 应用生态"这三层。**

三条核心判断：

1. **VNC 卡顿是架构性的，调参救不了。** 现有 `rkvnc` 用 `screencap` 抓整帧 + 软编码 PNG/zlib，上限 4fps，单帧成本 100ms+。要流畅必须换到 **MediaCodec 硬编码 H.264 + 零缓冲解码** 这条路上，而这正是 scrcpy 已经做对的地方（官方 35~70ms 延迟、60fps）。

2. **RK3576 自带"云手机"最缺的那块硬件。** 云手机厂商要花大代价做 GPU 虚拟化/SR-IOV 才能让安卓实例跑起来；我们这里是**一台真实的边缘安卓设备**，自带 Mali GPU + Rockchip VPU（H.264/H.265 硬编硬解）。远程桌面对我们是"加一层投屏"，对云厂商是"从零造一台虚拟安卓"，两者难度完全不是一个量级。

3. **headless 授权这个历史死结，在产品固件里可以一次性根除。** 之前卡在 scrcpy 手机 App 只支持配对、无屏幕点不了授权——那是因为被控端是"别人家的设备"。现在被控端是我们自己的固件，可以把 server 做成 **system 级常驻服务**，免授权、免 adb、开机即用。

---

## 1. 需求本质：你要的是"一台远程安卓手机"

把用户诉求翻译成技术语言：

> 被控端（小车上的 RK3576）跑一个完整的 Android 14，控制端（手机/平板/PC）通过一个 APP
> 实时看到被控端的桌面并反向操作它，体验等同"手里多了一台安卓手机"。

这样小车就能安装运行**任意安卓 APP**（地图、语音助手、摄像头 App、游戏、外设控制 App……），
生态的丰富度完全由 Android 应用商店兜底，而不是靠我们逐个做原生功能。

这正是"**云手机 / 远程手机**"的产品形态，区别只在于：

| 维度 | 云手机（红手指/华为 KooPhone） | 我们的形态 |
|------|-------------------------------|-----------|
| 被控端在哪 | 云端 KVM 虚拟化的安卓实例 | 用户自己的物理小车（边缘） |
| 图形渲染 | GPU 虚拟化 + SR-IOV 直通（重） | 本地 Mali GPU 原生渲染（零成本） |
| 视频编码 | 服务器 GPU/专用编码卡 | 本地 Rockchip VPU 硬编 |
| 网络 | 运营商专线 + UDP 推流 | WiFi 局域网 / 5G+Tailscale 隧道 |
| 触控回传 | virtio-input 内核直通 | Android InputManager 注入 |

结论：**我们做的是"私有化、边缘化的云手机"，且技术门槛远低于云厂商，因为被控端是真实设备。**

---

## 2. 现状诊断：为什么 VNC 卡

### 2.1 `rkvnc` 当前的抓屏/编码路径

```
每帧：fork 进程 → screencap 读整屏 RGBA (1200x1920) → 最近邻缩放到 600x960
     → 转 32bpp RGBA → libvncserver zlib/tight 软编码 → 发送
```

### 2.2 卡顿的三个根因（按影响排序）

| # | 根因 | 量化 | 说明 |
|---|------|------|------|
| 1 | **`screencap` 进程开销** | 每次 `popen` 起新进程，单帧 ~100–200ms | 抓屏走的是 SurfaceFlinger 的整帧合成 + 跨进程传输，本身就不是为高频设计的 |
| 2 | **软编码** | PNG/zlib/tight 全在 CPU 上，无硬件加速 | RK3576 的 VPU 硬编码器完全没用上；软编码高分辨率整帧 CPU 打满 |
| 3 | **帧率上限 + 无增量** | 硬顶 4fps，无 dirty-region 优化到极致 | 桌面静止时也在重复编码全帧，白烧 CPU 和带宽 |

这三条是 **RFB 协议 + screencap 抓屏** 这套组合的先天缺陷，改脚本、降分辨率、调压缩都只能缓解不能根治。

### 2.3 为什么 scrcpy 能到 35~70ms / 60fps

| 环节 | scrcpy 做法 | 我们的 rkvnc 做法 |
|------|-------------|-------------------|
| 抓屏 | `--new-display` 虚拟显示，SurfaceFlinger 直接出帧给编码器 | `screencap` 整帧跨进程读取 |
| 编码 | **MediaCodec 硬编 H.264**（VPU） | zlib/tight 软编 |
| 传输 | H.264 裸码流（压缩后体积小 1~2 个数量级） | 逐帧 PNG/zlib |
| 解码 | 客户端零缓冲，即解即显 | 客户端逐帧软解 |
| 输入 | InputManager / UHID 注入 | `input tap/swipe` 命令 |

一句话：**换编码器（软→硬）和换抓屏路径（整帧读→合成即出帧），是流畅度的全部秘密。**

---

## 3. 技术选型对比

| 方案 | 延迟/帧率 | 无显示可行 | headless 授权 | 产品化空间 | 投入 | 结论 |
|------|-----------|-----------|--------------|-----------|------|------|
| A. 继续优化 VNC | 差 | 差（依赖 MediaProjection） | 难 | 小 | 低 | ❌ 死路 |
| B. 官方 scrcpy + 第三方手机 App | 优 | 优（`--new-display`） | 配对死结 | 无（第三方 UI 无法品牌化） | 零 | ⚠️ 仅验证用 |
| C. **fork scrcpy server + 自研控制端 APP** | 优 | 优 | 固件级根除 | **大（完全可控）** | 中 | ✅ 推荐 |
| D. 完全自研协议/编码/传输 | 可控 | 可控 | 可控 | 大 | **极大** | ❌ 首期不取 |

### 3.1 方案 C 为什么是唯一正解

- **复用 scrcpy 已经趟平的深水区**：MediaCodec 硬编、低延迟传输、输入注入、音频转发（3.x 支持）、虚拟显示——这些是远程桌面的 80% 工作量，且都有坑（帧同步、PTS、分辨率协商、旋转、丢帧重连）。Apache 2.0 允许我们直接拿过来改。
- **产品化的价值集中在 scrcpy 不做的部分**：品牌 UI、设备发现/绑定/多设备、账号与权限、机器人控制面板、应用分发、弱网自适应、加密鉴权。这些才是"产品生态"的护城河。
- **被控端从"临时进程"变成"固件常驻服务"**：这是 headless 授权死结的彻底解法，见 §6.1。

### 3.2 为什么不一步到位用 WebRTC/云手机栈

- WebRTC 适合做**双向音视频通话**，但对"低延迟屏幕镜像 + 高保真触控回传"这套专有需求反而要额外造轮子；scrcpy 的专用协议在单被控端场景延迟更低、实现更薄。
- 云手机栈（KVM + GPU 虚拟化）解决的是"在无 GPU 的服务器上跑安卓"，我们根本没有这个问题，纯属用牛刀杀鸡。

> 演进方向：首期用 scrcpy 协议直连；将来要做**跨公网、多人围观、Web 端**时，再把媒体层替换成 WebRTC/QUIC，控制层复用。协议分层设计预留这个切换点即可。

---

## 4. 推荐架构

```plantuml
@startuml PLAN04-自研远程桌面架构
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

package "控制端 APP（手机/平板/PC）" {
  component "UI 层：品牌桌面 / 机器人面板 / 应用商店" as UI
  component "媒体层：H.264 硬解 + 零缓冲渲染" as DEC
  component "控制层：输入捕获(触控/键盘/摇杆)" as INP
  component "信令层：发现 / 绑定 / 鉴权 / 多设备" as SIG
}

package "RK3576 被控端（产品固件）" {
  component "remote-agent（system 常驻服务）\nfork 自 scrcpy-server" as AGENT
  component "虚拟显示 SurfaceFlinger" as VS
  component "MediaCodec VPU 硬编 H.264" as ENC
  component "InputManager 注入" as INPUT
  component "音频采集 (Mic) AAC/Opus" as AUD
}

component "Tailscale/WireGuard 隧道\n(局域网直连 / 5G 跨网)" as VPN

UI --> SIG : 信令(HTTPS/私有协议)
SIG <--> AGENT : 会话协商
DEC <--> ENC : H.264 码流(局域网 TCP / 5G 隧道)
INP <--> INPUT : 触控/按键事件
AGENT --> VS : createVirtualDisplay
AGENT --> AUD : 录音

note right of AGENT
  固件内置, root/system uid
  免授权 / 免 adb / 开机自启
end note
@enduml
```

### 4.1 被控端 `remote-agent`（关键改造）

把 scrcpy 的 `server` 从"客户端 `adb push` 再临时 `app_process` 启动"改造为：

- **固化进固件**：`remote-agent` 作为 `init.rc` 里的 `service`，`sys.boot_completed=1` 自启；
- **系统权限**：以 `system`/`root` uid 运行，SELinux 单独域（沿用 `rkvnc` 的 permissive 过渡思路，成熟后收紧 allow 规则）；
- **不依赖 adb**：监听本地 TCP 端口，用自研轻量信令协议做会话协商；控制面不再走 `adb shell`；
- **开机即用**：没有配对码、没有授权弹窗、没有"先 USB 授权一次"。

### 4.2 控制端 APP（产品化的主战场）

| 模块 | 说明 |
|------|------|
| 媒体渲染 | H.264 硬解（ExoPlayer/MediaCodec/FFmpeg），零缓冲低延迟渲染 |
| 输入捕获 | 触控（多指）、鼠标/键盘、**摇杆/云台等机器人专用控件**映射为触控事件 |
| 设备管理 | 发现（局域网 mDNS / 云端账号）、绑定、多设备列表、状态监控 |
| 应用生态 | 应用商店/应用分发（给小车"装 APP"）、快捷启动 |
| 账号与安全 | 登录、设备鉴权、加密传输、权限（谁能控制哪台车） |

### 4.3 数据面与控制面分离

- **媒体流**：H.264 裸码流，局域网走 TCP 直连（延迟最低），跨 5G 走 Tailscale/WireGuard 隧道（复用 PLAN03 决策）；
- **控制流**：触控/按键事件，与媒体流同隧道，但逻辑上独立（断线重连不丢画面、不串台）；
- **信令流**：发现/绑定/鉴权，首期局域网可省，跨网时走云端/自建协调服务。

---

## 5. 关键技术难点与对策

| # | 难点 | 风险 | 对策 |
|---|------|------|------|
| 1 | **无物理显示时的抓屏** | SurfaceFlinger 无活动 display，普通截屏黑屏 | 沿用 PLAN03 的 `--new-display` 虚拟显示；由 `remote-agent` 以系统权限 `createVirtualDisplay` 创建常驻虚拟屏 |
| 2 | **headless 授权** | MediaProjection 需弹窗授权，无屏点不了 | 系统 uid 直连 SurfaceFlinger 绕开 MediaProjection，不弹窗 |
| 3 | **输入注入的真实性** | `input` 命令延迟高、不支持多指顺滑 | 用 **UHID**（Android 12+，我们 14 满足）内核级注入，触控/鼠标/键盘都更真实 |
| 4 | **音频** | 机器人语音交互需要双向音频 | scrcpy 3.x 已支持被控端音频转发；后续加 TTS/ASR 走独立通道 |
| 5 | **RK3576 VPU 编解码能力** | 不确定 BSP 是否开放 H.264/H.265 硬编接口 | 先做技术验证：`MediaCodec` 枚举 `video/avc` encoder，实测能否 1080p@30 实时 |
| 6 | **部分 APP 拒绝在虚拟显示运行** | 依赖物理显示的 App 可能闪退 | 与 PLAN03 的 R6 相同；优先选 `resizeableActivity` 的 App，或提供"虚拟屏 + 假物理屏"双模 |
| 7 | **弱网/丢包** | 5G 抖动导致花屏、卡顿 | 码率自适应（参考 scrcpy `--bit-rate` 动态档位）、关键帧请求、断线自动重连 |
| 8 | **安全** | 被控端裸奔会被局域网内他人控制 | 强鉴权（token/证书），媒体与控制流加密，设备级 ACL |

### 5.1 首要技术验证（决定方案成立与否）

在写任何产品代码前，先用现有固件做一次 **POC**：

1. `scrcpy --new-display=1280x720` 直连 RK3576，确认虚拟显示 + 硬编 + 输入注入全链路可用；
2. `MediaCodec` 枚举确认 RK3576 有 `video/avc` 硬件编码器，并实测 1080p@30 的 CPU/延迟；
3. 确认 UHID 注入在 Android 14 + RK BSP 上可用。

三项都过 → 方案完全成立，进入自研。任何一项卡住 → 回到 §3 表重新评估。

#### 5.1.1 验证结果（2026-11-23，SSH 直连 `192.168.0.70` 实机）

| 项 | 结果 | 证据 |
|----|------|------|
| 硬编 H.264（720p/1080p） | ✅ **通过** | `screenrecord --size 1920x1080 --bit-rate 8M` 成功出 mp4（含 `avc1` 轨）；logcat：`CCodec: allocate(c2.rk.avc.encoder)` → `C2RKMpiEnc: [c2.rk.avc.encoder] version 1.14.8_[1]` → `Created component`；`Codec2Client: Available Codec2 services: "default" "software"`（default = vendor RK MPP 硬编） |
| 显示合成 → 编码链路 | ✅ **通过** | `screenrecord` 走的正是 SurfaceFlinger 合成帧 → MediaCodec 硬编，证明无物理显示下该链路可用（虚拟显示端到端已由下一行确认） |
| UHID 注入前提 | ✅ **具备** | `/dev/uhid` 存在（`crw-rw---- uhid uhid 10,239`），root 可写 |
| `--new-display` 虚拟显示 | ✅ **通过** | Windows 侧 scrcpy 5.0.1，`--new-display=1280x720` → server 报 `New display: 1280x720/213 (id=3~6)`；`dumpsys display` 出现 `type=VIRTUAL`、`uniqueId='virtual:com.android.shell,2000,scrcpy,0'`、`FLAG_OWN_CONTENT_ONLY` 的显示；logcat `DisplayManagerService: Virtual Display: creating DisplayDevice with VirtualDisplayAdapter` |
| UHID 端到端注入 | ✅ **通过** | logcat `Virtual HID Keyboard/Mouse [scrcpy]` 注册为 `/dev/input/event8/9`（`InputReader: Device added name='scrcpy'`）；实测点击使 `Settings`→`SubSettings`、BACK 键回退到 `Settings`、swipe 注入无拒绝 |

> **Windows 侧实测性能**（scrcpy 5.0.1，WiFi LAN，`--start-app=com.android.settings` 持续滑动）：
> 720p@4M peak 27fps（29 个样本中 23 个活跃）；1080p@8M peak 24fps；1200x1920@6M peak 28fps；720p@1M peak 32fps。
> 静止画面 fps=0 属正常（MediaCodec 按需出帧，`C2RKMpiEnc: ignore empty input`）；端到端延迟（秒表法）未测。
> 证据目录：`C:\Users\lucky\trae-debug-evidence\rk3576-scrcpy-m0\`。

> **回归手段**：`screenrecord --size 1920x1080 --bit-rate 8000000 /data/local/tmp/x.mp4` + `logcat | grep C2RKMpiEnc`
> 可在任何一次固件改动后快速确认硬编未回退。

#### 5.1.2 验收结论（WSL 侧复核，2026-11-23）

**结论：M0 通过（有条件）。可以进入 M1。**

| 验收项 | 判定 | 复核意见 |
|--------|------|----------|
| 虚拟显示 `--new-display` | ✅ 通过 | 证据充分：`dumpsys display` 的 `type=VIRTUAL` + `uniqueId='virtual:com.android.shell,2000,scrcpy,0'` + `FLAG_OWN_CONTENT_ONLY`，配合 `VirtualDisplayAdapter` 日志，属于可确认的独立虚拟显示，非原 1200x1920 主屏 |
| `--start-app` 在虚拟屏启动应用 | ✅ 通过 | Settings 能在虚拟屏正常拉起（`Settings`→`SubSettings` 跳转成功即是侧证） |
| UHID 端到端注入 | ✅ 通过 | `event8/9` + `InputReader: Device added name='scrcpy'`；点击/BACK/滑动均生效，链路完整 |
| 硬编 H.264 | ✅ 通过 | 与 WSL 侧 `c2.rk.avc.encoder` 证据一致 |
| 端到端延迟 <100ms | ⚠️ **未量化** | 文档自述"秒表法未测"，M0 退出条件中的这一项目前只有 scrcpy 官方口径（35~70ms）背书，缺本机实测 |
| 持续 30fps | ⚠️ 未达标 | peak 27fps（720p）/24fps（1080p），且样本含静态画面，尚不能区分"内容静止导致低帧"与"真实瓶颈" |

**遗留 3 项（M1 阶段内补齐即可，不阻塞 M1 启动）**：

1. **延迟量化**：用秒表对照法或"设备端渲染时间戳 vs 客户端显示帧"测 3 次取中位数，回填本表；
2. **持续帧率**：用持续动画源（本地视频全屏播放，或 `--start-app` 打开动态页面）测 sustained fps，确认 720p@30 能否稳住；
3. **UHID 命令固化**：记录 Windows 侧实际使用的完整命令（scrcpy 默认输入是 SDK 注入，本次出现 `Virtual HID ... [scrcpy]` 说明显式启用了 `--keyboard=uhid --mouse=uhid`）。M1 固化的 `remote-agent` 与自研控制端**必须显式指定 UHID**，否则会退化为 `input` 命令注入，多指手感与延迟都会变差。

> 证据存放：`C:\Users\lucky\trae-debug-evidence\rk3576-scrcpy-m0\`（Windows 本地）。建议把 `logcat.txt` 与关键截图同步一份到仓库 `docs/evidence/rk3576-scrcpy-m0/`，便于 WSL 侧复核与长期留档。



---

## 6. 产品生态规划（为什么这件事值得做）

用户的核心诉求是"**丰富机器人生态和应用场景**"。远程桌面只是底座，真正的产品形态是：

### 6.1 三层生态

```
┌─────────────────────────────────────────────┐
│  L3 应用生态：应用商店 / 开发者接入 / 场景模板 │  ← 产品差异化核心
├─────────────────────────────────────────────┤
│  L2 控制台：机器人控制面板 / 多设备 / 账号权限 │  ← 品牌化 UI
├─────────────────────────────────────────────┤
│  L1 底座：低延迟远程桌面（本文方案 C）         │  ← 技术底座，可用 scrcpy 复用
└─────────────────────────────────────────────┘
```

- **L1** 是本文论证的部分，投入可控（复用 scrcpy）；
- **L2** 是"精美定制 APP"的落点：摇杆、云台、速度、麦克风、语音、快捷指令，把机器人专用交互叠加在远程桌面上；
- **L3** 是真正的生态壁垒：小车上"能下载各种 APP"靠的是 Android 应用商店 + 我们筛选/适配的机器人场景包。

### 6.2 与 eAVB / 5G / Jetson 的衔接

| 已有模块 | 关系 |
|----------|------|
| eAVB 音频互联 | 远程桌面的音频走独立通道，不与 eAVB 的 AVTP 端点冲突；未来可让控制端"听到"小车的 eAVB 混音 |
| RG200U-CN 5G | 提供跨网数据通道，配合 Tailscale 隧道实现"随时随地控车" |
| Jetson（CatFinder） | 异构：RK3576 跑 Android 应用生态 + 远程桌面，Jetson 跑大模型推理，两者通过 LAN/eAVB 协同 |

---

## 7. 分期路线图

> 里程碑按"技术验证 → 最小可用 → 产品化"推进，每期有明确退出条件。

| 阶段 | 内容 | 退出条件 |
|------|------|---------|
| **M0 技术验证** | scrcpy `--new-display` POC；VPU 硬编实测；UHID 注入验证 | ✅ **通过（有条件）**：三项功能全部成立；延迟量化与 sustained fps 补测项见 §5.1.2 |
| **M1 最小可用** | fork server 固化为 `remote-agent`；自研控制端 APP 实现局域网直连 + 触控 + 画面 | 手机 WiFi 下流畅操控小车桌面 |
| **M2 产品化** | 品牌 UI、设备发现/绑定、账号鉴权、加密、多设备 | 陌生人无法控制你的车 |
| **M3 跨网** | Tailscale/自建协调服务，5G 远程操控 | 手机 5G 下可遥控小车 |
| **M4 生态** | 应用商店/场景包、机器人控制面板、语音 | 用户可自助给小车装 APP |

---

## 8. 风险与合规

| 类型 | 事项 | 对策 |
|------|------|------|
| 许可 | scrcpy 为 Apache 2.0，商用/修改/再分发均允许，需保留版权声明 | 合规引用，保留 LICENSE |
| 编码专利 | H.265 需缴纳专利费（HEVC Advance 等） | 首期用 H.264 规避；H.265 留待商用评估 |
| 数据合规 | 视频流含用户画面，跨境/存储需合规 | 端到端加密，默认不落盘，自建信令 |
| 安全 | 被控端被未授权控制 | 强鉴权 + ACL + 传输加密，禁止弱密码 |
| 应用生态合规 | 面向用户分发 App 需资质（应用商店/分发平台） | 首期面向自有设备，规模化前补资质 |

---

## 9. 决策记录 / 待确认

| 编号 | 决策/问题 | 状态 |
|------|-----------|------|
| ★D1 | 放弃继续优化 VNC，转向 MediaCodec 硬编方案 | 本文建议 |
| ★D2 | 自研方式 = fork scrcpy server（Apache 2.0）+ 自研控制端 APP，不从零造协议 | 本文建议 |
| ★D3 | 被控端 server 固化为系统级常驻服务，根除 headless 授权 | 本文建议 |
| Q11 | RK3576 BSP 是否开放 H.264 硬编码器（`video/avc`） | ✅ 已验证：`c2.rk.avc.encoder`（H.264，最高 4096x2160@60、20Mbps）+ `c2.rk.hevc.encoder`（H.265，4K@25），MPP/C2 组件与 HAL 服务均在 |
| Q15 | `media.codec` 服务缺失（`dumpsys media.codec` 报找不到）是否阻塞方案 | ✅ 已定因，**非缺陷、不阻塞**。`media.codec` 是传统 **OMX** 服务（模块 `android.hardware.media.omx@1.0-service`，`main_codecservice.cpp` → HIDL `IOmx`/`IOmxStore`）；`build/make/target/product/base_vendor.mk` 只在 `SHIPPING_API_LEVEL ≤ 33` 时打包它，本机 API 34 → AOSP 规范行为即不打包。RK3576 为纯 Codec2 平台：`android.hardware.media.c2@1.1-service`（`device/rockchip/common/modules/mediacodec.mk` 打包）+ `libcodec2_rk_store/libcodec2_rk_component/libmpp` + swcodec APEX 齐全，并设 `debug.stagefright.ccodec=4`。MediaCodec 在 14 走 C2 HAL，不经 `media.codec` |
| Q12 | UHID 注入在 Android 14 + RK BSP 是否可用 | ✅ 已验证端到端：`/dev/uhid` 存在；scrcpy UHID 模式注册 `event8/9`（`InputReader: Device added name='scrcpy'`），点击/BACK/滑动均生效（详见 §5.1.1、§5.1.2） |
| Q13 | 首期是否只做局域网（不做 5G 跨网）以降低复杂度 | 待产品确认 |
| Q14 | 控制端 APP 首期平台：Android 优先，iOS/PC 何时跟进 | 待产品确认 |

---

## 10. 参考

- scrcpy 官方（Apache 2.0）：https://github.com/Genymobile/scrcpy
- scrcpy 虚拟显示：https://github.com/Genymobile/scrcpy/blob/master/doc/virtual-display.md
- scrcpy 3.0 更新（虚拟显示 / OpenGL 滤镜）：https://scrcpy.org/changelog/
- 云手机底层技术（GPU 虚拟化 + 硬编推流）：https://www.chinac.com/Cloud/news/25546.html
- 华为云 KooPhone（云手机产品形态参考）：https://support.huaweicloud.com/koophone/
- 既有方案：PLAN03（无显示 5G 远程桌面）、GUIDE08（远程桌面交接）
