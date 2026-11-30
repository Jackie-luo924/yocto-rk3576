# Debug Session: rk3576-wlan0-missing
- **Status**: [FIXED]
- **progress_status**: verified
- **Issue**: RK3576（Android 14，无物理屏）烧录新镜像后，用户反馈"没有 WLAN"；wlan0 未连通，Windows 无法通过 WiFi adb 连接 192.168.0.70:5555 做 scrcpy 远程桌面。
- **Evidence Source**: adb shell 运行时查询（getprop / logcat / dmesg / ip / dumpsys wifi），针对 USB 设备序列号 c20179177d64bcc
- **Evidence Directory**: C:\Users\lucky\trae-debug-evidence\rk3576-wlan0-missing
- **Debug Server**: N/A（设备侧状态通过 adb 直接采集，无应用代码可插桩）
- **Log File**: C:\Users\lucky\trae-debug-evidence\rk3576-wlan0-missing\*.log

## Reproduction Steps
1. RK3576 上电，USB 连 Windows → adb devices 可见 c20179177d64bcc
2. 采集运行时状态：发现 `settings get global wifi_on = 0`、`cmd wifi status = Wifi is disabled`、`ip link wlan0 = state DOWN`、无 DHCP 地址、ping 网关 "Network is unreachable"
3. 最小运行时修复：`cmd wifi set-wifi-enabled enabled` → WiFi 立即关联 TP-LINK_5G_3578 并拿到 DHCP，证实根因
4. 定位源码 bug → 修复并部署到设备 /vendor → 重启验证全自动恢复

## Hypotheses & Verification
| ID | Hypothesis | Likelihood | Effort | Evidence |
|----|------------|------------|--------|----------|
| A | 烧的是旧镜像，不含固件修复与固化属性 | High | Low | REJECTED — ro.build.date=2026-11-19，persist.remote.wifi.{ssid,password,static_ip} 均在 |
| B | bcmdhd 固件文件缺失或加载失败 | High | Low | REJECTED — fw_bcmdhd.bin 存在(630KB)，wlan.driver.status=ok，dmesg 显示驱动加载并注册 wlan0 |
| C | wlan0 网络接口未出现 | High | Low | REJECTED — wlan0 存在于 /sys/class/net，但 state DOWN（因 WiFi 框架关闭） |
| D | 开机脚本 remote-desktop-setup.sh 未执行 | Med | Low | REJECTED — logcat 显示脚本完整跑完，但执行逻辑有 bug |
| E | WiFi 未连 / 静态 IP 未保留 / ADB TCP 未开 | Med | Low | CONFIRMED（根因）— 见下 |

## Root Cause（已证实）
开机脚本 `/vendor/bin/remote-desktop-setup.sh`（源码 `device/rockchip/rk3576/remote-desktop-setup.sh`）两处缺陷：

1. **WiFi 没被真正打开**：`cmd wifi set-wifi-enabled enabled` 被放在 `if [ "$WLAN_STATUS" != "ok" ]` 分支内，仅当驱动未加载时才执行。本镜像驱动加载正常（`wlan.driver.status=ok`），所以该分支被跳过 → WiFi 框架保持默认关闭（`wifi_on=0`）→ `connect-network` 空操作 → wlan0 始终 DOWN。
2. **静态 IP 被冲掉**：脚本在 wlan0 未 UP/未拿到 DHCP 时就 `ip addr add 192.168.0.70`；待 WifiService/IpClient 配置接口时把这个手工地址清除。实测：手动打开 WiFi 后 `192.168.0.70` 从 `ip addr` 中消失。

## Fix（最小修复）
修改 `remote-desktop-setup.sh`：
- 第 1 节：**无条件** `settings put global wifi_on 1` + `cmd wifi set-wifi-enabled enabled`（不再依赖驱动状态判断），保留 wlan0 出现等待。
- 第 1b 节：改为等待 `wlan0 state UP` 且获得非静态的 DHCP 主地址后，再 `ip addr add` 静态地址；先 del 后 add 幂等；3 秒后校验，丢失则补加一次。

部署：`adb root` + `adb remount`（overlayfs）→ `adb push` 修正脚本到 `/vendor/bin/remote-desktop-setup.sh` → 行尾规范化 → chmod 755。设备与本地 MD5 一致：`928bd16ebcace648df1c96fc8c513ced`。源码同步修改，下次重编译即正确。

## Log Evidence
- Pre-fix（采集证据见 adb-evidence.log / adb-evidence2.log）：`wifi_on=0`、`curState=DisabledState`、wlan0 DOWN、无 DHCP、ping unreachable。
- 最小修复即时验证（fix-verify.log）：`cmd wifi set-wifi-enabled enabled` 后 wifi_on=1，关联 TP-LINK_5G_3578，DHCP 192.168.0.101，ping 网关 0% 丢包。
- 重启后全自动验证（reboot-verify.log，零手动干预）：
  - sys.boot_completed=1，wifi_on=1，WiFi 已关联 TP-LINK_5G_3578（5GHz，DHCP 192.168.0.101）
  - wlan0：UP，含 192.168.0.101 + **192.168.0.70/24 secondary（保留成功）**
  - logcat：`enabling WiFi` → `waiting for wlan0 UP + DHCP` → `static IP 192.168.0.70 added` → `ADB TCP 5555`
  - 设备 ping 192.168.0.1：0% 丢包
  - Windows ping 192.168.0.70：0% 丢包；`adb connect 192.168.0.70:5555` → connected，`adb devices` 显示 `192.168.0.70:5555 device`

## Verification Conclusion
pre-fix：WiFi 关闭、wlan0 DOWN、无 IP、不可达 → post-fix（重启后）：WiFi 自启关联、静态 IP 保留、ADB TCP 可用、Windows 可直连。根因消除，无回归。

## Final Evidence Gate
- **Evidence Sources**: adb -s c20179177d64bcc shell 系列命令输出（见 C:\Users\lucky\trae-debug-evidence\rk3576-wlan0-missing\*.log）
- **progress_status**: verified
- **Hypothesis Conclusions**: A=REJECTED, B=REJECTED, C=REJECTED, D=REJECTED, E=CONFIRMED

---

## Follow-up（2026-11-19 晚）：消除 `.101`，`.70` 固化为 wlan0 唯一主地址

- **Status**: [FIXED], **progress_status**: verified

### 新现象
上一版修复后 wlan0 同时持有 DHCP `192.168.0.101`（主）与附加的 `192.168.0.70`（辅助 secondary）。用户要求只保留 `.70`。

### 根因（已证实）
已保存 WiFi 网络在 store 中 `IpAssignment=DHCP`，IpClient 每次连接都跑 DHCP 拿到 `.101`；开机脚本附加的 `.70` 只是辅助地址，无法阻止 `.101`。`cmd wifi` 无静态 IP 子命令，只能直接编辑 `WifiConfigStore.xml`。
- 活动 store 路径（Android 14）：`/data/misc/apexdata/com.android.wifi/WifiConfigStore.xml`（`/data/misc/wifi/` 在 Android 14 不存在）。
- 框架**仅冷启动时读盘**：`cmd wifi set-wifi-enabled` 切换 / `trigger-recovery` 都不会重读磁盘，反而会把内存配置写回覆盖磁盘改动 → 改 store 后必须 `adb reboot`。
- Android 14 的 XML 格式：静态值（`LinkAddress` / `LinkPrefixLength` / `GatewayAddress` / `DNSServers`）是 `<IpConfiguration>` 的**直接子元素**，**无** `<StaticIpConfiguration>` 包裹层。加包裹层 → `XmlPullParserException` → store 反序列化失败 → 丢失全部已保存网络。

### 修复（已进源码 + 已部署设备）
`device/rockchip/rk3576/remote-desktop-setup.sh` 第 1b 节重写为 `ensure_static_ip()`：
- 读 `persist.remote.wifi.static_ip`（默认 `192.168.0.70`），网关/前缀/DNS 可由 `persist.remote.wifi.static_gateway/static_prefix/static_dns` 覆盖（`device.mk` 已固化默认 `.1`/`24`/`.1`），不设则从 `static_ip` 推导。
- **幂等**：store 已是 `IpAssignment=STATIC` 且 `LinkAddress=.70` → 跳过。
- **自愈**：否则用 awk 把每个 `<IpConfiguration>` 块替换为静态配置，`chown system:system` / `chmod 600` / `restorecon` 后冷重启一次。
- **防启动循环**：`persist.remote.wifi.static_retry` 最多 2 次；超限放弃改写，兜底逻辑把 `.70` 作为辅助地址加上，永不失联。

### 验证（零手动干预）
1. 把 DHCP 备份写回活动 store（模拟重刷/恢复出厂）→ 重启 → 脚本检测 DHCP、改写、二次重启。
2. 最终：`ip -4 addr show wlan0` **仅** `inet 192.168.0.70/24`，无 `.101`；`cmd wifi status` → `IP: /192.168.0.70`，网络 `VALIDATED`；`adb connect 192.168.0.70:5555` 成功。
3. 再次重启：logcat `static-ip: already STATIC 192.168.0.70, skip`，无额外重启，`static_retry` 稳定为 1。
4. 脚本 awk 干跑产物 `awk_patched.xml` 经 PowerShell `[xml]` 校验良构、无 BOM、LF 行尾；与 `store_static.xml`（已验证可用模板）格式一致。

### 结论
`.101` 已彻底消除，wlan0 主地址固化为 `192.168.0.70`。改动在源码（`device/rockchip/rk3576/`），重编译重烧后全自动；恢复出厂/重烧后脚本自愈一次即落在 `.70`。
