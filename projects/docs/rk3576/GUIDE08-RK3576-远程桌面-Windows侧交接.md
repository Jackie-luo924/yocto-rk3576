# RK3576 无屏幕远程桌面 — Windows 侧交接文档

> **用途**：本项目在 WSL（Linux）侧完成了 Android 镜像编译与配置，但 WSL 无法直连 USB 设备与局域网 ADB，需由 **Windows 侧 agent** 接续完成设备侧排查与手机端连接验证。
>
> **创建时间**：2026-11-19
> **关联设计文档**：[PLAN03-RK3576-无显示5G远程桌面设计.md](../architecture/PLAN03-RK3576-无显示5G远程桌面设计.md)
> **关联脚本目录**：`/home/jluo/yocto-rk3576/remote-desktop/`

---

## 0. ✅ 解决记录（2026-11-19 更新）

**问题已解决，并经重启后全自动验证通过。** 根因不在镜像/固件，而在开机脚本 `remote-desktop-setup.sh` 的两处逻辑缺陷：

1. **WiFi 没被真正打开**：脚本把 `cmd wifi set-wifi-enabled enabled` 放在 `if [ wlan.driver.status != "ok" ]` 分支里。本镜像 WiFi 驱动加载正常（`wlan.driver.status=ok`），于是该分支被跳过，Android 框架的 WiFi 开关保持默认关闭（`wifi_on=0`），`connect-network` 成为空操作 → wlan0 始终 DOWN、无 DHCP、ping 网关 "Network is unreachable"。
2. **静态 IP 被冲掉**：脚本在 wlan0 未 UP / 未拿到 DHCP 时就附加 `192.168.0.70`，被 WifiService/IpClient 重新配置接口时清除（打开 WiFi 后该地址从 `ip addr` 消失）。

**修复**（源码 `device/rockchip/rk3576/remote-desktop-setup.sh`，并已通过 `adb remount` push 到设备 `/vendor/bin/`）：
- 第 1 节：**无条件**执行 `settings put global wifi_on 1` + `cmd wifi set-wifi-enabled enabled`，不再依赖驱动状态判断。
- 第 1b 节：静态 IP 改为等待 wlan0 `state UP` 且获得非静态的 DHCP 主地址后再附加（先 del 后 add 幂等），3 秒后校验，丢失则补加一次。
- `device.mk` 的 `PRODUCT_PROPERTY_OVERRIDES` 增补 `persist.adb.tcp.port=5555`，使镜像烧录后 adbd 启动即监听 5555（此前仅靠开机脚本兜底，重烧后会延迟/丢失）。

> 固化边界说明：脚本修复 + `device.mk` 属性已进源码，**重编译重烧镜像即全自动**，无需再手动 push。当前设备上的 overlayfs 热修在普通重启后保留（已验证），但恢复出厂 / 擦除 userdata / 重烧旧镜像会丢失该层——故以源码固化为准。

**重启后验证（零手动干预）**：`wifi_on=1`、WiFi 自动关联 `TP-LINK_5G_3578`（5GHz）、wlan0 同时持有 DHCP `192.168.0.101` 与静态 `192.168.0.70/24 secondary`、设备/Windows 双向 ping 通、`adb connect 192.168.0.70:5555` → connected。采集证据见 `C:\Users\lucky\trae-debug-evidence\rk3576-wlan0-missing\`。

> 若日后重编译重烧镜像：源码已含修复，烧后即正确；若烧回未含修复的旧镜像，需重新 `adb remount` 把修正版脚本 push 到 `/vendor/bin/`。

### 0.1 更新（2026-11-19 晚）：消除 DHCP 地址 `.101`，`.70` 固化为 wlan0 唯一主地址

> 本节**取代**上一版「`.70` 作为辅助地址、与 DHCP `.101` 并存」的方案——现 wlan0 只保留 `.70`。

**现象**：上一版修复后 wlan0 同时持有 DHCP 分配的 `192.168.0.101`（主地址）和开机脚本附加的 `192.168.0.70`（辅助地址）；用户要求只保留 `.70`。

**根因**：已保存 WiFi 网络在 `WifiConfigStore.xml` 中 `<string name="IpAssignment">DHCP</string>`，IpClient 每次连接都会跑 DHCP 拿到 `.101`；附加的 `.70` 只是辅助地址，无法阻止 `.101`。`cmd wifi` 无静态 IP 子命令，只能直接编辑 store。

**修复**（已进源码 `device/rockchip/rk3576/remote-desktop-setup.sh` 第 1b 节 + `device.mk` 属性，并已 push 到设备 `/vendor/bin/`）：
- 开机脚本读取 `persist.remote.wifi.static_ip`（默认 `192.168.0.70`），检查活动 store **`/data/misc/apexdata/com.android.wifi/WifiConfigStore.xml`**（Android 14 路径；`/data/misc/wifi/` 在 Android 14 不存在）。
- **幂等**：若已是 `IpAssignment=STATIC` 且 `LinkAddress=192.168.0.70` → 跳过，不重启。
- **自愈**：否则用 awk 把每个 `<IpConfiguration>…</IpConfiguration>` 块整体改写为静态配置（`LinkAddress` / `LinkPrefixLength` / `GatewayAddress` / `DNSServers` 直接作为 `IpConfiguration` 的子元素，**无 `<StaticIpConfiguration>` 包裹层**——Android 14 格式，加包裹层会触发 `XmlPullParserException` 导致 store 反序列化失败、丢失全部已保存网络）；随后 `chown system:system` / `chmod 600` / `restorecon`，**冷重启**让 WifiService 重读磁盘（`cmd wifi set-wifi-enabled` 切换 / `trigger-recovery` 都不会重读磁盘，反而会把内存配置写回覆盖改动）。
- **防启动循环**：`persist.remote.wifi.static_retry` 计数，最多改写 2 次，超限放弃改写；兜底逻辑最多等 30s，若 wlan0 仍无 `.70` 才把它作为辅助地址加上，保证设备永不失联。
- `device.mk` 的 `PRODUCT_PROPERTY_OVERRIDES` 增补 `persist.remote.wifi.static_gateway` / `static_prefix` / `static_dns`（默认 `192.168.0.1` / `24` / `192.168.0.1`），均可运行时 `setprop` 覆盖；不设时脚本从 `static_ip` 推导。

**验证（零手动干预，全程 USB 仅用于取证）**：把 DHCP 备份写回活动 store 模拟重刷/恢复出厂状态 → 重启 → 开机脚本检测到 DHCP、自动改写 store 并二次重启 → 最终 `ip -4 addr show wlan0` **仅** `inet 192.168.0.70/24`（无 `.101`），`cmd wifi status` 显示 `IP: /192.168.0.70` 且网络 `VALIDATED`，`adb connect 192.168.0.70:5555` 成功；再次重启 logcat 显示 `static-ip: already STATIC 192.168.0.70, skip`，无额外重启、`static_retry` 稳定为 1。证据见 `C:\Users\lucky\trae-debug-evidence\rk3576-wlan0-missing\`（`store_static.xml` 为模板，`awk_patched.xml` 为脚本 awk 干跑产物）。

> 固化边界：脚本与属性均已进源码，**重编译重烧镜像即全自动**（恢复出厂/重烧后 store 回到 DHCP，脚本会自愈改写一次并重启，最终落在 `.70`）。当前设备 overlayfs 层的 push 与源码一致。

### 0.2 更新（2026-11-22）：改用 VNC 集成，手机无需 scrcpy/配对

**为什么放弃手机端 scrcpy**：`remote-desktop/apks/scrcpy.apk`（`invalid.lena.scrcpy` v0.5）经 `aapt2 dump resources` 确认**只实现"无线调试配对"流程**（字符串 `pair_a_device` / `label_pairing` / `bad_pair_port`），没有"直连 `adb connect ip:port`"入口，因此在无屏幕设备上没有可用路径。

**新方案：固件内置原生 VNC 服务 `rkvnc`**

| 项目 | 内容 |
|---|---|
| 实现 | 静态 aarch64 单文件，`/vendor/bin/rkvnc`，root + permissive SELinux 域 `rkvnc` |
| 截屏 | 直接调用 `/system/bin/screencap`（root 运行无需 MediaProjection 授权） |
| 输入 | 调用 `/system/bin/input tap/swipe/keyevent`（不依赖 uinput 设备关联显示） |
| 协议 | libvncserver（RFB 3.8，支持 VNC 密码认证、zlib/tight 压缩） |
| 分辨率 | 1200x1920 按 `-s 2` 缩放为 600x960，默认 4 fps |
| 端口/密码 | `5900` / 默认 `rk3576`（`setprop persist.rkvnc.password <新密码>` 覆盖） |
| 开机自启 | `init.rk3576.rc` 中 `service rkvnc`，`sys.boot_completed=1` 启动 |
| 空闲开销 | 无客户端连接时不截屏，进程常驻约 20 MB |

**手机端用法**：安装任意 VNC 客户端（RealVNC Viewer / TigerVNC / bVNC / VNC Viewer 等），地址填
`192.168.0.70:5900`，密码 `rk3576`，即可查看并点击/滑动/输入。

> 已在设备上实测：VNC 客户端成功获取 600x960 实时画面，并通过 VNC 点击"允许"按钮关闭了系统无线调试授权弹窗，证明截屏与输入注入均生效。

#### 0.2.1 遗留问题与下一步（2026-11-22 夜）

1. **旧固件 SSH 实际起不来**：`/vendor/bin/ssh-setup.sh` 用了 `-s`（编译时已关闭密码认证，该选项不存在会直接退出）且 `-R` 会在只读的 `/etc/dropbear` 下生成主机密钥而失败。已在源码修复：去掉 `-s`/`-R`，改用 `/vendor/bin/dropbearkey` 在 `/data/misc/dropbear` 生成 3 种主机密钥（`device.mk` 已增装 `dropbearkey`）。**需重新编译烧录才生效。**
2. **编译被 WSL 内存卡死**：soong 峰值约 24 GB，而 WSL 仅 11.6 GB，构建在 swap 中长时间零进展（实测 25 分钟仅 2% CPU）。已把 `C:\Users\lucky\.wslconfig` 改为 `memory=16GB / swap=32GB`，**需在 Windows 执行 `wsl --shutdown` 后重新进入 WSL** 才生效。
3. **重启后要做的**：`docker rm -f android14-build`，然后按 GUIDE03 的强制约束用 `./build.sh -Au -J2` 重新编译；产物 `update.img` 拷到 `C:\Users\lucky\Desktop\rk3576_recovery\`。
4. 设备当前离线（`192.168.0.70` / `.101` 均 ping 不通），需检查供电/网线或重启板子。

---

## 一、项目目标

RK3576 开发板运行 **Android 14，不接任何物理显示设备**，通过 **WiFi** 让手机远程控制 Android 桌面（scrcpy 虚拟显示）。

- 零账号、零服务器、零配对码（局域网方案）
- RK3576 端开机全自动：连 WiFi → 设静态 IP → 开 ADB → 无屏幕无操作
- 手机端装 scrcpy 客户端，直连固定地址

---

## 二、WSL 侧已完成的工作

### 2.1 重编了 Android 镜像

- **镜像路径**：`/home/jluo/yocto-rk3576/Android14/rockdev/Image-rk3576_u/update.img`
  - 大小 2.1GB，编译时间 2026-11-19 21:45
  - WSL 路径，Windows 侧可通过 `\\wsl$\...` 访问或另行拷贝
- **编译产物验证通过**：`vendor/build.prop` 含以下固化属性
  ```
  persist.remote.wifi.ssid=TP-LINK_5G_3578
  persist.remote.wifi.password=lucky2025
  persist.remote.wifi.static_ip=192.168.0.70
  ```

### 2.2 镜像内固化的改动清单

| 改动 | 文件 | 说明 |
|------|------|------|
| 开机自启脚本 | `device/rockchip/rk3576/remote-desktop-setup.sh` | 打包到 `/vendor/bin/`，开机后自动执行 |
| init 服务注册 | `device/rockchip/rk3576/init.rk3576.rc` | `on property:sys.boot_completed=1` 时启动脚本 |
| 脚本打包 | `device/rockchip/rk3576/device.mk` | `PRODUCT_COPY_FILES` 把脚本拷进 vendor |
| WiFi 固件修复 | `device/rockchip/rk3576/device.mk` + `wifi_bt.mk` | 把 AP6256 固件复制为 bcmdhd 驱动期望的文件名（**修复 wlan0 不出现的根因**） |
| 默认网络属性 | `device/rockchip/rk3576/device.mk` | `PRODUCT_PROPERTY_OVERRIDES` 固化 SSID/密码/静态 IP |

### 2.3 开机脚本做了什么（`remote-desktop-setup.sh`）

1. **WiFi 自动连接**：读 `persist.remote.wifi.ssid/password`，执行 `cmd wifi connect-network`
2. **静态 IP**：读 `persist.remote.wifi.static_ip`，给 wlan0 **附加**辅助地址 `192.168.0.70/24`（不影响 DHCP 主地址）
3. **ADB over TCP**：`setprop persist.adb.tcp.port 5555` + 重启 adbd
4. **无线调试**：`settings put global adb_wifi_enabled 1`
5. **日志输出**：`logcat -s remote-desktop` 可查看执行情况

### 2.4 下载了手机端 APK

- **路径**：`/home/jluo/yocto-rk3576/remote-desktop/apks/scrcpy.apk`
- **来源**：F-Droid 清华镜像，`invalid.lena.scrcpy` v0.5（7.2MB）
- 这是**手机端**装的客户端，需传到荣耀手机安装

---

## 三、当前卡点

### 3.1 现象

1. WSL 侧执行 `adb connect 192.168.0.70:5555` 报 **`No route to host`**（WSL 网络隔离，连不上局域网设备，正常，**不代表 RK3576 有问题**）
2. 用户反馈：**"RK3576 上也没有 WLAN 了"** —— 即 `wlan0` 可能没出现或 WiFi 没连上
3. RK3576 通过 **USB** 连接 Windows，设备序列号：**`c20179177d64bcc`**
4. **手机端 scrcpy App 报"端口要 1~65535"**：用户在 App 的「Pair a device」界面 Device address 填 `192.168.0.70:5555`、Pairing port 填 `37123`，App 提示 `Pairing port must be a number from 1 to 65535`。根因是该界面走 **Android 11+ 无线调试配对流程**，需要 RK3576 屏幕上弹出的真实**配对端口 + 6 位配对码**，而 RK3576 **无屏幕 → 永远拿不到 → 此路不通**。

### 3.2 无屏幕设备的 ADB 授权死结（重要）

即使绕过配对，手机 App 用的是**它自己的 ADB 密钥**，RK3576 首次连接会弹「允许 USB 调试？」对话框，**无屏幕又点不了「允许」**。所以手机直连 RK3576 有两层障碍：

| 障碍 | 原因 | 解法 |
|------|------|------|
| 配对码 | Android 11+ 无线调试配对需屏幕显示码 | 用传统 `adb tcpip 5555`（镜像已开），走非配对连接 |
| ADB 授权 | 首次连接弹授权对话框，无屏幕点不了 | 设 `ro.adb.secure=0`（免授权）或**预置手机的 ADB 公钥**到 `/data/misc/adb/adb_keys` |

> **结论**：在解决 ADB 授权之前，**手机端大概率连不上**。推荐**先用 PC 端 scrcpy 验证整条链路**（PC 端 ADB 密钥已通过 USB 授权过），再回头解决手机授权。

### 3.3 待确认的关键问题

| 问题 | 排查命令（Windows adb） |
|------|------------------------|
| 烧的是不是最新镜像？ | `adb -s c20179177d64bcc shell getprop ro.build.date` / 对比镜像时间 |
| 开机脚本有没有执行？ | `adb -s c20179177d64bcc logcat -s remote-desktop` |
| wlan0 在不在？ | `adb -s c20179177d64bcc shell ls /sys/class/net/` |
| WiFi 驱动加载没？ | `adb -s c20179177d64bcc shell getprop wlan.driver.status` |
| bcmdhd 固件加载日志 | `adb -s c20179177d64bcc shell dmesg \| grep -i bcmdhd` |
| 固化属性在不在？ | `adb -s c20179177d64bcc shell getprop \| grep persist.remote` |
| wlan0 IP 情况 | `adb -s c20179177d64bcc shell ip addr show wlan0` |
| ADB TCP 开没开 | `adb -s c20179177d64bcc shell getprop persist.adb.tcp.port` |
| 192.168.0.70 附加没 | `adb -s c20179177d64bcc shell ip addr show wlan0 \| grep 192.168.0.70` |

---

## 四、Windows 侧操作步骤

### 前置准备

1. Windows 已安装 **adb**（Android SDK platform-tools），`adb` 在 PATH 中
2. RK3576 用 **USB** 连 Windows，设备管理器能识别（序列号 `c20179177d64bcc`）
3. Windows 和 RK3576 连**同一个 WiFi**：`TP-LINK_5G_3578`（密码 `lucky2025`）
4. 确认 RK3576 已烧录**最新 update.img**（含 WiFi 固件修复 + 固化属性）

### 步骤 1：确认 USB 连接 + 烧录镜像版本

```cmd
adb devices
```
应看到 `c20179177d64bcc  device`。

确认烧的是新镜像（对比编译时间）：
```cmd
adb -s c20179177d64bcc shell getprop ro.build.date
adb -s c20179177d64bcc shell getprop persist.remote.wifi.ssid
```
第二条应输出 `TP-LINK_5G_3578`。**如果输出空**，说明烧的是旧镜像，需重新烧录 `/home/jluo/yocto-rk3576/Android14/rockdev/Image-rk3576_u/update.img`。

### 步骤 2：排查 WLAN（核心问题）

```cmd
:: 看开机脚本执行日志
adb -s c20179177d64bcc logcat -d -s remote-desktop

:: 看 wlan0 是否存在
adb -s c20179177d64bcc shell ls /sys/class/net/

:: 看 WiFi 驱动状态
adb -s c20179177d64bcc shell getprop wlan.driver.status

:: 看 bcmdhd 驱动加载日志（关键：固件是否加载成功）
adb -s c20179177d64bcc shell dmesg | findstr /i "bcmdhd firmware wlan"

:: 看固件文件是否存在
adb -s c20179177d64bcc shell ls -l /vendor/etc/firmware/fw_bcmdhd.bin
```

**预期**：
- `wlan.driver.status` = `ok`
- `ls /sys/class/net/` 含 `wlan0`
- dmesg 含 bcmdhd 固件加载成功信息，无 "firmware" 加载失败

**如果 wlan0 不在**：
- 多半是烧的旧镜像（没有固件修复）→ 重烧最新镜像
- 或固件文件缺失 → 用 USB 推送：`adb push <固件> /vendor/etc/firmware/`（需 remount）

### 步骤 3：确认 WiFi 已连接 + 静态 IP 生效

```cmd
:: WiFi 是否连上 TP-LINK_5G_3578
adb -s c20179177d64bcc shell dumpsys wifi | findstr /i "SSID TP-LINK"

:: wlan0 的所有 IP（应含 DHCP 主地址 + 192.168.0.70）
adb -s c20179177d64bcc shell ip addr show wlan0

:: 确认 192.168.0.70 在
adb -s c20179177d64bcc shell ip addr show wlan0 | findstr 192.168.0.70
```

**如果没连上 WiFi**（手动触发，临时验证）：
```cmd
adb -s c20179177d64bcc shell cmd wifi set-wifi-enabled enabled
:: 等待几秒
adb -s c20179177d64bcc shell cmd wifi connect-network "TP-LINK_5G_3578" wpa2 "lucky2025"
```

### 步骤 4：确认 ADB TCP 5555 开启

```cmd
adb -s c20179177d64bcc shell getprop persist.adb.tcp.port
```
应输出 `5555`。如果为空，手动开：
```cmd
adb -s c20179177d64bcc shell setprop persist.adb.tcp.port 5555
adb -s c20179177d64bcc shell stop adbd
adb -s c20179177d64bcc shell start adbd
```

### 步骤 5：Windows 通过 WiFi 连接 RK3576（拔掉 USB 前验证）

```cmd
:: 先确认 Windows 能 ping 通 RK3576
ping 192.168.0.70

:: WiFi ADB 连接
adb connect 192.168.0.70:5555
adb devices
```
应看到 `192.168.0.70:5555  device`。

> 注意：如果 ping 不通，检查 Windows 是否连的是 `TP-LINK_5G_3578`，以及路由器网段是否为 `192.168.0.x`。

### 步骤 6：PC 端 scrcpy 验证画面（推荐先做）

Windows 装 [scrcpy 桌面版](https://github.com/Genymobile/scrcpy/releases)，然后：
```cmd
scrcpy -s 192.168.0.70:5555 --new-display=1920x1080/320
```
应弹出 RK3576 的虚拟桌面窗口，可键鼠操作。这能验证整条链路（ADB + 虚拟显示 + 编码）是否正常。

### 步骤 7：手机端连接（有授权死结，需先处理）

> ⚠️ **前置条件**：步骤 6（PC 端 scrcpy）必须先成功。如果 PC 端连不上，手机端更连不上，先别折腾手机。

#### 7.1 为什么手机 App 会报"端口要 1~65535"

`invalid.lena.scrcpy` 这个 App 的主界面是 **Android 11+ 无线调试「配对」流程**，不是给我们这种无屏幕设备用的：

- 它要你填「Device address」+「Pairing port and code」（配对端口 + 6 位配对码）
- 这两个值**必须从 RK3576 的屏幕上**，进 设置 → 开发者选项 → 无线调试 →「Pair device with pairing code」弹框里读取
- RK3576 **无屏幕** → 永远拿不到真实配对码 → 所以填什么都会报错，**配对这条路彻底走不通**

我们镜像开的是**传统 `adb tcpip 5555`**（步骤 4 已验证），**不需要配对码**。

#### 7.2 在 App 里找「直接连接」入口（试这个）

打开 App 后，**不要在「Pair a device」界面填**。先找：
- 右上角 **≡ 菜单** → 找「Connect / Add device / 直接连接 / 连接到 IP」之类入口
- 或主界面 "Saved devices" 区域的 **+ / Add** 按钮
- 填入 `192.168.0.70`，端口 `5555`，**跳过配对码**，直接连接

> 如果 App 根本没有"直接连接"入口、只有配对界面 → 这个 App 不适合无屏幕设备，换客户端或走下面的授权方案。

#### 7.3 ADB 授权问题（✅ 已确认当前镜像免授权，手机大概率不会卡）

> **2026-11-21 实测确认**：当前镜像是 `ro.build.type=userdebug`、`ro.debuggable=1`，且 `/data/misc/adb/adb_keys` 为空（无预置密钥），但 WSL 侧全新 adb key 仍能以 **`device`** 状态连上 WiFi ADB。这证明 **userdebug 默认 `ro.adb.secure` 行为为免授权**（adbd 不校验 key）。因此手机 App 连接时**不会弹授权对话框**，当前镜像可直接用，无需为授权重编。

如果未来换成 user 版本（会校验 key），再用以下方案：

**方案 A：镜像固化 `ro.adb.secure=0`（双保险，已加入 device.mk）**
已在 [device.mk](file:///home/jluo/yocto-rk3576/Android14/device/rockchip/rk3576/device.mk) 的 `PRODUCT_PROPERTY_OVERRIDES` 中追加 `ro.adb.secure=0`。**当前镜像已免授权，暂不需重编**；下次重编时会自动带上，作为双保险。
> 注意：免授权有安全风险（同网段任何人都能 adb 连），仅限自有可信网络。

**方案 B：预置手机 App 的 ADB 公钥到 RK3576**
1. 手机 App 首次启动会生成密钥对，公钥在 App 私有目录
2. 取出公钥（需 root 手机或 App 导出功能），追加到 RK3576 的 `/data/misc/adb/adb_keys`
3. 重启 adbd，该手机即可免授权连接

#### 7.4 临时替代：用 PC 控制手机，或换客户端

- **最快验证**：PC 端 scrcpy（步骤 6）已经能控制 RK3576，先用它干活
- 换客户端：找支持"直接 adb connect（非配对）"的 Android scrcpy 客户端，并配合方案 A/B 解决授权

> **重要原则**：每一步都要以实际命令输出为准。比如手机端连不上时，在 PC 上 `adb devices` 看 RK3576 是 `device` 还是 `unauthorized`——`unauthorized` 就是授权问题，`offline` 是连接问题，不要凭感觉下结论。

---

## 五、预期成功状态

```
adb connect 192.168.0.70:5555   →  connected
adb devices                     →  192.168.0.70:5555  device
adb shell ip addr show wlan0    →  含 192.168.0.70
PC scrcpy 连接                   →  显示 RK3576 虚拟桌面，可操作
手机 scrcpy App 连接 192.168.0.70:5555 → 显示桌面，可触控
```

---

## 六、附录：关键文件速查

| 文件 | WSL 路径 | 说明 |
|------|---------|------|
| 最新镜像 | `/home/jluo/yocto-rk3576/Android14/rockdev/Image-rk3576_u/update.img` | 烧录用 |
| 手机端 APK | `/home/jluo/yocto-rk3576/remote-desktop/apks/scrcpy.apk` | 装到荣耀手机 |
| 开机脚本源码 | `/home/jluo/yocto-rk3576/Android14/device/rockchip/rk3576/remote-desktop-setup.sh` | 已打包进镜像 |
| 设备配置 | `/home/jluo/yocto-rk3576/Android14/device/rockchip/rk3576/device.mk` | 固化属性在此 |
| 设计文档 | `/home/jluo/yocto-rk3576/docs/architecture/PLAN03-RK3576-无显示5G远程桌面设计.md` | 整体方案 |
| PC 端连接脚本 | `/home/jluo/yocto-rk3576/remote-desktop/scrcpy-connect.sh` | 仅 Linux 用，Windows 直接用 scrcpy 命令 |
| 首次配置脚本 | `/home/jluo/yocto-rk3576/remote-desktop/setup-rk3576.sh` | 仅 Linux 用；新镜像已固化属性，通常无需再跑 |

---

## 七、注意事项

1. **路由器网段**：固化静态 IP 是 `192.168.0.70`，请确认 `TP-LINK_5G_3578` 路由器的 LAN 网段是 `192.168.0.x`。如果是 `192.168.1.x`，需改属性：`adb shell setprop persist.remote.wifi.static_ip 192.168.1.70`，重启生效。
2. **静态 IP 是辅助地址**：`192.168.0.70` 是附加到 wlan0 的第二个地址，不影响 DHCP 分配的主地址。手机连 `192.168.0.70` 即可。
3. **WiFi 密码明文在镜像里**：仅适用于自有开发网络。
4. **scrcpy App 配对问题**：这是当前最大不确定性——若该 App 强制要求配对码而无直接连接入口，需换客户端或用 PC 控制。优先用步骤 6（PC scrcpy）验证链路。
