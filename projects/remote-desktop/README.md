# RK3576 远程桌面 — Tailscale + scrcpy 实现

> 对应设计文档：[PLAN03-RK3576-无显示5G远程桌面设计](../docs/architecture/PLAN03-RK3576-无显示5G远程桌面设计.md)

无物理显示 + 5G 网络下，用手机远程控制 RK3576 Android 桌面。

## 架构

```
手机 (Tailscale + scrcpy 客户端)
        │  WireGuard 加密隧道 (100.64.0.0/10)
        ▼
RK3576 (Tailscale + ADB TCP:5555 + scrcpy 虚拟显示)
        │  USB 2.0
        ▼
RG200U-CN 5G modem ──► 运营商 5G 空口
```

## 文件说明

| 文件 | 用途 | 运行位置 |
|------|------|---------|
| `setup-rk3576.sh` | RK3576 一键配置（ADB TCP + 虚拟显示默认值 + Tailscale） | PC（通过 adb） |
| `scrcpy-connect.sh` | PC 端通过 Tailscale IP 连接 scrcpy | PC |
| `tailscale-acl.json` | Tailscale ACL 安全策略（仅放行 5555 端口） | Tailscale 管理后台 |

## 部署步骤

### 一、RK3576 端配置

> **内置开机自启**：Android 镜像已集成 `remote-desktop-setup.sh`（见
> `device/rockchip/rk3576/remote-desktop-setup.sh`），开机后自动完成
> WiFi 连接、ADB TCP、无线调试、Tailscale 自启。
> 首次只需通过 `setup-rk3576.sh` 写入配置属性即可。

```bash
cd remote-desktop/

# 1. 下载 Tailscale Android APK 到本目录
wget https://pkgs.tailscale.com/stable/tailscale-android-latest.apk -O tailscale.apk

# 2. USB 连接 RK3576，运行配置脚本（含 WiFi + Tailscale 自启）
./setup-rk3576.sh \
  --wifi-ssid "你的WiFi名称" \
  --wifi-password "你的WiFi密码" \
  --authkey tskey-xxxxxx

# 若不需要 WiFi 自动连接或暂不配 Tailscale：
./setup-rk3576.sh
```

脚本写入的 persist 属性（重启后由开机脚本读取执行）：

| 属性 | 作用 |
|------|------|
| `persist.remote.wifi.ssid` | WiFi 自动连接 SSID |
| `persist.remote.wifi.password` | WiFi 密码（空=开放网络） |
| `persist.remote.tailscale.enable` | 开机自启 Tailscale（1=开） |
| `persist.adb.tcp.port` | ADB TCP 端口（默认 5555） |

**无需重编镜像的快速验证**（直接推送脚本测试）：
```bash
adb push Android14/device/rockchip/rk3576/remote-desktop-setup.sh /data/local/tmp/
adb shell chmod 755 /data/local/tmp/remote-desktop-setup.sh
adb shell /data/local/tmp/remote-desktop-setup.sh
adb logcat -s remote-desktop
```

脚本完成后会输出 RK3576 的 Tailscale IP（如 `100.64.1.2`）。

### 二、Tailscale ACL 安全策略

1. 打开 https://login.tailscale.com/admin/acls
2. 将 [tailscale-acl.json](./tailscale-acl.json) 内容粘贴覆盖
3. 保存

该策略只允许手机访问 RK3576 的 **5555 端口**（ADB/scrcpy），禁止访问其他服务。

### 三、手机端配置（无需开发 APP）

手机端使用现成的开源 App，无需自行开发：

**App 选择**：

| App | 来源 | 说明 |
|-----|------|------|
| **scrcpy**（`invalid.lena.scrcpy`） | [F-Droid](https://f-droid.org/packages/invalid.lena.scrcpy/) | 开源，直接实现 scrcpy 协议，支持虚拟显示、触控、音频、剪贴板 |
| Termux + scrcpy + Termux:X11 | F-Droid | 极客方案，在手机上跑完整桌面版 scrcpy |
| RustDesk / AnyDesk | 应用商店 | 若 scrcpy 方案不顺手的备选，自带 NAT 穿透 |

**推荐用 F-Droid 的 scrcpy App**（作者 Lena，基于 Genymobile scrcpy 源码，Apache 2.0）。

**连接步骤**：

1. 手机安装 **Tailscale**（登录同一 tailnet）
2. 手机安装 **scrcpy** App（F-Droid 搜索 `invalid.lena.scrcpy`）
3. RK3576 端开启 **无线调试**：
   - 设置 → 开发者选项 → 无线调试 → 开启
   - 记下页面上显示的 `IP 地址和端口`（如 `100.64.1.2:37123`）
   - 点「使用配对码配对设备」，记下配对码（6 位数字）和配对端口
4. 手机打开 scrcpy App：
   - 填入 RK3576 的 Tailscale IP + 无线调试端口（如 `100.64.1.2:37123`）
   - 填入配对码和配对端口完成首次配对
   - 连接后自动创建虚拟显示（1920x1080），可触控操作

> **注意**：F-Droid 的 scrcpy App 走 Android 11+ 的「无线调试」协议（带 TLS + 配对码），而非传统的 `adb tcpip 5555`。
> 因此 RK3576 端需开启「无线调试」，Tailscale ACL 需放行无线调试的动态端口（见下方 ACL 调整）。

**Tailscale ACL 调整**（放行无线调试端口）：

无线调试端口是动态的，建议在 ACL 中放行 RK3576 的高端口段，或改用传统 `adb tcpip 5555`（见下）。

若希望用固定端口 5555（传统 ADB over TCP），RK3576 端执行：
```bash
adb tcpip 5555
```
此时手机端需用支持传统 ADB 的客户端（如 Termux + scrcpy），而非 F-Droid 的 scrcpy App。

### 四、PC 端连接（可选，调试用）

```bash
# 确保 PC 已安装 Tailscale 并登录同一 tailnet
./scrcpy-connect.sh 100.64.1.2
```

## 5G 弱网优化

若 5G 信号弱导致卡顿，降低码率和分辨率：

```bash
BIT_RATE=2M MAX_FPS=15 VD_WIDTH=1280 VD_HEIGHT=720 ./scrcpy-connect.sh 100.64.1.2
```

手机端在 scrcpy 客户端中相应调低参数。

## 故障排查

| 现象 | 原因 | 解决 |
|------|------|------|
| `adb connect` 超时 | Tailscale 未连通 | 确认两端 Tailscale 在线，ping `100.64.1.2` |
| scrcpy 黑屏 | 虚拟显示未创建 | 确认 scrcpy >= 3.0，使用 `--new-display` 参数 |
| 连接被拒 | ACL 未放行 5555 | 检查 tailscale-acl.json 是否已应用 |
| 5G 下频繁断连 | 信号弱 / DERP 中继延迟 | 降低码率分辨率，或切换更近的 DERP 节点 |

## 安全说明

- Tailscale 端到端加密（WireGuard），DERP 中继无法解密
- ACL 策略仅放行 5555 端口，外部设备无法访问 RK3576 其他服务
- 建议为 Tailscale tailnet 启用两步验证
