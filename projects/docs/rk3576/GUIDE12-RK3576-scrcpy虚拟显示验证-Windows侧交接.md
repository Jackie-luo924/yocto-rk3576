# GUIDE12 — RK3576 scrcpy 虚拟显示验证（Windows 侧交接）

> **用途**：WSL 侧已完成 M0 的技术验证（硬编、UHID、服务端），但 `scrcpy --new-display` 这一项
> 需要 adb 端到端，WSL 无法提供 adb。本文把剩余验证工作交给具备 adb 的 **Windows 侧 agent** 执行。
>
> **创建时间**：2026-11-23
> **上游文档**：[PLAN04 自研远程安卓桌面 APP 可行性分析](../architecture/PLAN04-RK3576-自研远程安卓桌面APP可行性分析.md) §5.1
> **关联文档**：[GUIDE08 远程桌面 Windows 侧交接](GUIDE08-RK3576-远程桌面-Windows侧交接.md)、[PLAN03 无显示 5G 远程桌面](../architecture/PLAN03-RK3576-无显示5G远程桌面设计.md)

---

## 0. 任务一句话

在 Windows 上用 **scrcpy 3.x** 对 RK3576 执行 `--new-display`，验证"**虚拟显示 → MediaCodec 硬编 → 网络传输 → 电脑端显示 → 输入注入回设备**"这条全链路是否成立，并把证据与结论回填到 PLAN04 §5.1.1。

**这一项是 PLAN04 方案的最后一块拼图。** 通过 → 直接进入 M1（把 scrcpy server 固化为 `remote-agent`）；不通过 → 需要重新评估虚拟显示方案（见 §7）。

---

## 1. 已确认的现状（不要重复验证）

以下均已在 2026-11-23 由 WSL 侧通过 SSH 在实机上验证通过：

| 项 | 结论 | 证据 |
|----|------|------|
| 硬编 H.264 720p / 1080p | ✅ 可用 | `screenrecord --size 1920x1080 --bit-rate 8000000` 成功出含 `avc1` 的 mp4 |
| 编码器组件 | ✅ `c2.rk.avc.encoder`（RK MPP v1.14.8） | logcat：`CCodec: allocate(c2.rk.avc.encoder)` / `C2RKMpiEnc` |
| Codec2 服务 | ✅ `"default"`(vendor 硬编) + `"software"` | logcat：`Codec2Client: Available Codec2 services` |
| 显示合成 → 编码链路 | ✅ 无物理显示下可用 | screenrecord 本身即走该链路 |
| `/dev/uhid` | ✅ 存在，`crw-rw---- uhid uhid 10,239` | `ls -l /dev/uhid` |
| `media.codec` 服务缺失 | ✅ 正常，非缺陷 | Android 14（API 34）不再打包 OMX 服务，纯 C2 平台 |

**设备信息**

| 项 | 值 |
|---|---|
| IP（WiFi） | `192.168.0.70/24`，网关 `192.168.0.1`，SSID `TP-LINK_5G_3578`（5GHz） |
| adb TCP 端口 | `5555`（固件已固化 `persist.adb.tcp.port=5555`、`ro.adb.secure=0`，**不弹授权框**） |
| USB 序列号 | `c20179177d64bcc` |
| 物理屏分辨率 | `1200x1920`（无物理显示，由 SurfaceFlinger 虚拟输出） |
| 固件 | 2026-11-23 00:28 编译；`update.img` 位于 `C:\Users\lucky\Desktop\rk3576_recovery\`，md5 `dbd1b07c17d725613ba5ba1119b397a9` |
| SSH（备用通道） | 私钥 `C:\Users\lucky\Desktop\rk3576_recovery\rk3576_ssh`，`ssh -i rk3576_ssh root@192.168.0.70`（**密码登录已禁用**，必须用这把私钥） |
| 现有 VNC | `192.168.0.70:5900`，密码 `rk3576`（可用于交叉对照画面） |

---

## 2. 前置检查（先做，3 分钟）

```cmd
adb version
adb connect 192.168.0.70:5555
adb devices
```

预期：`192.168.0.70:5555   device`（不是 `unauthorized` / `offline`）。

若 `device` 未出现，按顺序排查：

```cmd
ping 192.168.0.70
adb kill-server && adb start-server && adb connect 192.168.0.70:5555
:: WiFi 不通时改用 USB
adb devices
adb -s c20179177d64bcc shell getprop ro.build.date
```

设备健康快检（应能看到 rkvnc / dropbear 进程、5900 监听）：

```cmd
adb -s 192.168.0.70:5555 shell "ps -A | grep -E 'rkvnc|dropbear'"
adb -s 192.168.0.70:5555 shell "netstat -tlnp | grep 5900"
```

---

## 3. 安装 scrcpy（必须 ≥ 3.0）

`--new-display` 是 **scrcpy 3.0** 才引入的。Windows 上：

```cmd
winget install --id Genymobile.scrcpy -e
scrcpy --version
```

若 winget 不可用或版本 < 3.0，从官方 release 下载 win64 包解压使用：
`https://github.com/Genymobile/scrcpy/releases`（注意：若 GitHub 直连困难，用镜像或代理获取）。

**记录 `scrcpy --version` 的完整输出到报告中。**

---

## 4. 主验证：`--new-display`

### 4.1 最小命令（先跑这个）

```cmd
scrcpy -s 192.168.0.70:5555 --new-display=1280x720 --max-fps=30 --video-bit-rate=4M --no-audio --print-fps
```

参数说明：

| 参数 | 作用 | 为什么这么设 |
|---|---|---|
| `-s 192.168.0.70:5555` | 指定网络设备 | 避免多设备歧义 |
| `--new-display=1280x720` | 新建虚拟显示 | **本次验证的核心** |
| `--max-fps=30` | 限帧 | 与产品目标一致 |
| `--video-bit-rate=4M` | 码率 | 局域网合理值 |
| `--no-audio` | 关音频 | 先隔离变量，音频单独测 |
| `--print-fps` | 控制台打印实时 fps | 量化流畅度 |

### 4.2 预期现象（PASS 判据）

1. 电脑弹出 scrcpy 窗口，画面是**一个空的新桌面**（不是 1200x1920 的原桌面），窗口比例 16:9；
2. 控制台持续打印 `fps: xx`，稳定在 **25~30**；
3. 在窗口里点击/滑动有响应——因为是新建的空显示，需要先打开一个 App（见 4.3）；
4. 设备上 `adb shell dumpsys display | findstr -i virtual` 能看到新增的虚拟显示条目。

### 4.3 输入注入验证（UHID）

在 scrcpy 窗口内操作，同时另开一个 cmd 观察：

```cmd
:: 观察输入设备是否被创建（UHID 路径）
adb -s 192.168.0.70:5555 shell "ls -l /dev/uhid; getevent -pl 2>/dev/null | findstr -i scrcpy"
```

操作步骤（在虚拟显示窗口里）：

1. 从屏幕底部上滑 → 应出现应用抽屉/桌面（验证**滑动**注入）；
2. 点击"设置"图标 → 应打开设置页（验证**点击**注入）；
3. 键盘输入：打开设置 → 搜索框，输入 `display`（验证**键盘**注入）；
4. 记录每一步是否生效。

### 4.4 多分辨率与码率梯度（各跑 30 秒）

| 配置 | 命令片段 | 关注点 |
|---|---|---|
| 720p / 4M | `--new-display=1280x720 --video-bit-rate=4M` | 基线 |
| 1080p / 8M | `--new-display=1920x1080 --video-bit-rate=8M` | 目标画质 |
| 竖屏 1200x1920 | `--new-display=1200x1920 --video-bit-rate=6M` | 与现有 VNC 画面对照（VNC 为 600x960） |
| 低码率 1M | `--new-display=1280x720 --video-bit-rate=1M` | 5G 弱网档位参考 |

每档记录：**实际 fps**（`--print-fps`）、**画面是否清晰/有无花屏**、**操作跟手程度（主观 1~5 分）**。

### 4.5 录制证据（必做）

```cmd
scrcpy -s 192.168.0.70:5555 --new-display=1280x720 --max-fps=30 --video-bit-rate=4M --no-audio ^
       --record C:\Users\lucky\trae-debug-evidence\rk3576-scrcpy-m0\newdisplay-720p.mp4 --time-limit=30
```

把 `.mp4` 保留在证据目录，可直观看到延迟与流畅度。

### 4.6 延迟粗测（可选但推荐）

用手机秒表或 `https://time.is` 的全屏时钟，与 scrcpy 窗口并排拍摄，读取差值即为端到端延迟（含拍摄误差）。记录 3 次取中位数。

---

## 5. 设备侧取证（与上面操作同步）

另开一个 cmd，在操作期间抓日志：

```cmd
adb -s 192.168.0.70:5555 logcat -c
:: ……执行 4.1~4.4 的操作……
adb -s 192.168.0.70:5555 logcat -d > C:\Users\lucky\trae-debug-evidence\rk3576-scrcpy-m0\logcat.txt
```

报告里至少摘出这几类行：

| 关键行 | 说明 |
|---|---|
| `allocate(c2.rk.avc.encoder)` / `Created component` | 确认真走 RK 硬编 |
| `DisplayDeviceInfo{... FLAG_PRIVATE ...}` 或 `VirtualDisplay` | 虚拟显示创建成功 |
| `CCodec` / `C2RKMpiEnc` 的 `dropped` / `error` | 有无丢帧/异常 |
| `screencap` 或 `SurfaceFlinger` 报错 | 有无合成异常 |

---

## 6. 结果判定与回填

按下面模板把结论写回 PLAN04 §5.1.1（agent 修改文档即可）：

```markdown
| `--new-display` 虚拟显示 | ✅/❌ | scrcpy x.y，`--new-display=1280x720`，fps=xx，[观察到的现象] |
| UHID 端到端注入 | ✅/❌ | 点击/滑动/键盘是否生效，/dev/uhid 是否被占用 |
```

同时补充一行实测性能：

```markdown
实测：720p@30fps 稳定；1080p@30fps fps=xx；端到端延迟约 xx ms（秒表法）
```

**证据目录统一放**：`C:\Users\lucky\trae-debug-evidence\rk3576-scrcpy-m0\`
（包含：`scrcpy-version.txt`、`newdisplay-720p.mp4`、`logcat.txt`、截图若干）

---

## 7. 失败分支怎么处理（不要在设备上乱改）

| 现象 | 可能原因 | 处理 |
|---|---|---|
| `Could not create virtual display` | 该 BSP 的 SurfaceFlinger/DisplayManager 未开放虚拟显示，或 SELinux 限制 | **不要改固件**，直接记录完整报错 + `adb shell dumpsys display` 输出，回填 PLAN04 标 ❌，交由 WSL 侧评估（退路：改造 `remote-agent` 直接 `createVirtualDisplay`，或以 1200x1920 原显示为主） |
| 窗口黑屏 / 无画面 | 虚拟显示未渲染首帧 | 尝试 `--new-display=1280x720/240`（带 dpi）、加 `--no-control` 交叉排查；记录 `dumpsys SurfaceFlinger --display-id` |
| 画面有但输入无效 | UHID 被占用或注入被拦 | 记录 `getevent -pl` 与 logcat 中 `InputDispatcher`/`uhid` 报错；备用验证：`adb shell input tap 500 500` 是否生效（区分"注入通道"与"scrcpy 控制通道"） |
| adb 连不上 | WiFi 掉线 / 板子重启中 | 等 30s 重试；仍不行改 USB；**不要重烧固件** |
| scrcpy 版本 < 3.0 | 不支持 `--new-display` | 升级到 3.x 后重跑 |

---

## 8. 禁止事项

- **不要重新烧录固件**（当前固件已含全部所需改动；重烧会清 `/data`，SSH 公钥与 WiFi 配置会回退）
- **不要修改 WiFi / IP / adb 端口配置**
- **不要 `rm -rf /data`** 或做恢复出厂
- **不要修改 `device/rockchip` 下源码**——本阶段只做验证，不做改码
- 设备侧临时文件只放在 `/data/local/tmp/` 下

---

## 9. 交付清单

- [ ] `scrcpy --version` 输出
- [ ] `adb devices` 输出
- [ ] 4.1 最小命令的控制台输出（含 fps）
- [ ] 4.4 四档分辨率的 fps 与主观评分表
- [ ] `newdisplay-720p.mp4` 录屏
- [ ] `logcat.txt`（含 `c2.rk.avc.encoder` 与虚拟显示相关行）
- [ ] 输入注入四项（点击/滑动/键盘/长按）逐项结论
- [ ] PLAN04 §5.1.1 表格已回填（✅/❌）
- [ ] 一句话结论：**M0 是否可进入 M1**
