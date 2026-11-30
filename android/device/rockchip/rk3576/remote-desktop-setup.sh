#!/system/bin/sh
#
# remote-desktop-setup.sh — RK3576 无头远程桌面开机初始化
#
# 依据 PLAN03：RK3576 不接物理显示，通过 5G/WiFi + Tailscale 实现
# 手机远程控制 Android 桌面（scrcpy 虚拟显示）。
#
# 本脚本在开机后执行，完成：
#   1. WiFi 自动连接（配置 persist.remote.wifi.ssid / persist.remote.wifi.password）
#   1b. 固化静态 IP（persist.remote.wifi.static_ip）—— 改写 WifiConfigStore.xml，
#       使 wlan0 主地址固定，不再出现 DHCP 分配的其它地址；幂等+自愈，失败回退为辅助地址
#   2. ADB over TCP（5555）— 供 PC / Termux+scrcpy 连接
#   3. 无线调试 — 供 F-Droid scrcpy App 连接
#   4. Tailscale 服务自启
#
# 配置方式（首次需 USB 连 PC 或串口执行）：
#   adb shell setprop persist.remote.wifi.ssid "你的WiFi名"
#   adb shell setprop persist.remote.wifi.password "你的WiFi密码"
#   adb shell setprop persist.remote.tailscale.enable 1
#
# 日志：logcat -s remote-desktop
#

set -u

TAG="remote-desktop"

# 读取可配置参数（通过 persist 属性设置）
WIFI_SSID=$(getprop persist.remote.wifi.ssid)
WIFI_PASS=$(getprop persist.remote.wifi.password)
ADB_PORT=$(getprop persist.remote.adb.port)
ADB_PORT=${ADB_PORT:-5555}
TAILSCALE_ENABLE=$(getprop persist.remote.tailscale.enable)
TAILSCALE_ENABLE=${TAILSCALE_ENABLE:-0}
# 静态 IP（可选）：设置后固化为 wlan0 主地址，手机端永远连此地址，无需查 IP
# 例如 setprop persist.remote.wifi.static_ip 192.168.1.100
# 网关/前缀/DNS 可单独覆盖；不设则默认从 static_ip 推导（末位 .1，前缀 24，DNS 同网关）
STATIC_IP=$(getprop persist.remote.wifi.static_ip)
STATIC_GATEWAY=$(getprop persist.remote.wifi.static_gateway)
STATIC_PREFIX=$(getprop persist.remote.wifi.static_prefix)
STATIC_DNS=$(getprop persist.remote.wifi.static_dns)

log() {
    /system/bin/log -t "$TAG" -p "$1" "$2"
}

log i "=== remote-desktop setup start ==="

# ============================================================
# 1. WiFi 自动连接
# ============================================================
if [ -n "$WIFI_SSID" ]; then
    log i "WiFi: enabling WiFi and connecting to '$WIFI_SSID'"

    # 持久化 WiFi 开关为开（防止框架默认关闭导致开机不连）
    settings put global wifi_on 1 2>/dev/null || true
    # 无条件打开 WiFi：驱动可能已加载(wlan.driver.status=ok)但射频因开关关闭而断电
    cmd wifi set-wifi-enabled enabled 2>/dev/null || true

    # 等待 wlan0 接口出现（驱动加载）
    tries=0
    while [ ! -e /sys/class/net/wlan0 ] && [ "$tries" -lt 30 ]; do
        sleep 1
        tries=$((tries + 1))
    done

    if [ -e /sys/class/net/wlan0 ]; then
        log i "WiFi: wlan0 present, connecting..."
        if [ -n "$WIFI_PASS" ]; then
            cmd wifi connect-network "$WIFI_SSID" wpa2 "$WIFI_PASS" 2>/dev/null || \
                log w "WiFi: connect-network failed (may already be connected)"
        else
            cmd wifi connect-network "$WIFI_SSID" open 2>/dev/null || \
                log w "WiFi: connect-network failed (open network)"
        fi
    else
        log w "WiFi: wlan0 not found, skip"
    fi
else
    log i "WiFi: persist.remote.wifi.ssid not set, skip auto-connect"
fi

# ============================================================
# 1b. 固化静态 IP —— 改写 WifiConfigStore.xml，使 wlan0 主地址固定为 $STATIC_IP
#     不再出现 DHCP 分配的其它地址（如 .101）。
#     - 幂等：store 已是 STATIC 且 LinkAddress 正确则跳过
#     - 自愈：否则改写 store 并重启一次让 WifiService 冷启动重读
#     - 防启动循环：persist.remote.wifi.static_retry 最多 2 次，超限放弃改写
#     - 兜底：改写未生效时仍把 $STATIC_IP 作为辅助地址加上，保证 .70 永远可达
# ============================================================
WIFI_STORE=/data/misc/apexdata/com.android.wifi/WifiConfigStore.xml

ensure_static_ip() {
    [ -n "$STATIC_IP" ] || return 0
    [ -e /sys/class/net/wlan0 ] || return 0
    [ -f "$WIFI_STORE" ] || return 0

    # 前缀/网关/DNS：属性可覆盖，否则默认推导（末位 .1，前缀 24，DNS 同网关）
    prefix=${STATIC_PREFIX:-24}
    gateway=${STATIC_GATEWAY:-$(echo "$STATIC_IP" | sed 's/\.[0-9]*$/.1/')}
    dns=${STATIC_DNS:-$gateway}

    # 幂等检查（-F 按字面匹配，避免 IP 中的 . 被当作正则通配）
    if grep -Fq '<string name="IpAssignment">STATIC</string>' "$WIFI_STORE" 2>/dev/null \
       && grep -Fq "<string name=\"LinkAddress\">$STATIC_IP</string>" "$WIFI_STORE" 2>/dev/null; then
        log i "static-ip: already STATIC $STATIC_IP, skip"
        return 0
    fi

    # 防启动循环：最多改写 2 次（persist 属性跨重启保留）
    retry=$(getprop persist.remote.wifi.static_retry)
    retry=${retry:-0}
    if [ "$retry" -ge 2 ] 2>/dev/null; then
        log w "static-ip: retry limit ($retry) reached, skip store patch (fallback to secondary)"
        return 1
    fi

    log i "static-ip: patch store -> STATIC $STATIC_IP/$prefix gw $gateway dns $dns (retry=$retry)"
    setprop persist.remote.wifi.static_retry $((retry + 1))

    # 先关 WiFi，避免框架在改写期间把内存配置写回磁盘覆盖我们的修改
    cmd wifi set-wifi-enabled disabled 2>/dev/null || true
    sleep 1

    # 备份
    cp "$WIFI_STORE" "${WIFI_STORE}.static.bak" 2>/dev/null || true

    tmp="${WIFI_STORE}.new"
    # 把每个 <IpConfiguration>..</IpConfiguration> 块整体替换为静态配置。
    # Android 14 格式：静态值直接是 IpConfiguration 的子元素，
    # 无 <StaticIpConfiguration> 包裹层（格式错会导致 store 反序列化失败、丢全部网络）。
    awk -v ip="$STATIC_IP" -v prefix="$prefix" -v gw="$gateway" -v dns="$dns" '
        /<IpConfiguration>/ { in_blk=1; next }
        in_blk && /<\/IpConfiguration>/ {
            in_blk=0
            print "<IpConfiguration>"
            print "<string name=\"IpAssignment\">STATIC</string>"
            print "<string name=\"LinkAddress\">" ip "</string>"
            print "<int name=\"LinkPrefixLength\" value=\"" prefix "\" />"
            print "<string name=\"GatewayAddress\">" gw "</string>"
            print "<string-array name=\"DNSServers\" num=\"1\">"
            print "<item value=\"" dns "\" />"
            print "</string-array>"
            print "<string name=\"ProxySettings\">NONE</string>"
            print "</IpConfiguration>"
            next
        }
        in_blk { next }
        { print }
    ' "$WIFI_STORE" > "$tmp"

    # 校验：必须含正确静态块，且仍保留 ConfigKey（防止 awk 写坏导致丢网络）
    if grep -Fq "<string name=\"LinkAddress\">$STATIC_IP</string>" "$tmp" 2>/dev/null \
       && grep -Fq '<string name="IpAssignment">STATIC</string>' "$tmp" 2>/dev/null \
       && grep -q 'ConfigKey' "$tmp" 2>/dev/null; then
        cat "$tmp" > "$WIFI_STORE"
        chown system:system "$WIFI_STORE" 2>/dev/null || true
        chmod 600 "$WIFI_STORE" 2>/dev/null || true
        restorecon "$WIFI_STORE" 2>/dev/null || true
        rm -f "$tmp"
        log i "static-ip: store patched OK, rebooting to let WifiService reload"
        sync
        # 延迟 2s 让 log 落盘，再冷重启（wifi toggle/trigger-recovery 不会重读磁盘）
        ( sleep 2; setprop sys.powerctl reboot ) &
        return 0
    else
        log w "static-ip: patched store validation FAILED, restoring backup"
        rm -f "$tmp"
        [ -f "${WIFI_STORE}.static.bak" ] && cat "${WIFI_STORE}.static.bak" > "$WIFI_STORE"
        cmd wifi set-wifi-enabled enabled 2>/dev/null || true
        return 1
    fi
}
ensure_static_ip

# 兜底：若 wlan0 上始终没有 $STATIC_IP（静态未生效/未保存网络/重试超限），
# 先等最多 30s 让框架把静态主地址配上；仍没有才附加为辅助地址，保证可达且不误报。
if [ -n "$STATIC_IP" ] && [ -e /sys/class/net/wlan0 ]; then
    prefix=${prefix:-24}
    tries=0
    while [ "$tries" -lt 30 ]; do
        ip addr show wlan0 2>/dev/null | grep -Fq "$STATIC_IP" && break
        sleep 1
        tries=$((tries + 1))
    done
    if ! ip addr show wlan0 2>/dev/null | grep -Fq "$STATIC_IP"; then
        ip addr add "$STATIC_IP/$prefix" dev wlan0 2>/dev/null && \
            log i "static-ip(fallback): added $STATIC_IP/$prefix as secondary" || \
            log w "static-ip(fallback): failed to add $STATIC_IP"
    fi
fi

# ============================================================
# 2. ADB over TCP（固定端口 5555，供 PC / Termux+scrcpy）
# ============================================================
log i "ADB: enabling TCP on port $ADB_PORT"
# 强制关闭无线调试 TLS 配对模式：确保 adbd 始终明文监听，
# 防止误设 persist.adb.tls_server.enable=1 后 USB/WiFi 全部失联。
# （无线调试配对码由下方单独流程获取，不需要常驻 TLS。）
setprop persist.adb.tls_server.enable 0
setprop persist.adb.tcp.port "$ADB_PORT"
# 重启 adbd 使端口/tls 设置生效
setprop ctl.restart adbd 2>/dev/null || true

# ============================================================
# 3. 无线调试（供 F-Droid scrcpy App）
# ============================================================
# 注：无线调试需要首次配对，配对信息可通过以下命令获取：
#   adb shell dumpsys wifi | grep -A5 "Wireless debugging"
log i "ADB: enabling wireless debugging"
settings put global adb_wifi_enabled 1 2>/dev/null || true

# ============================================================
# 4. Tailscale 服务自启
# ============================================================
if [ "$TAILSCALE_ENABLE" = "1" ]; then
    TS_PKG="com.tailscale.ipn"
    if pm list packages | grep -q "$TS_PKG"; then
        log i "Tailscale: starting IPN service"
        am start-foreground-service -n "${TS_PKG}/.IPNService" 2>/dev/null || \
        am startservice -n "${TS_PKG}/.IPNService" 2>/dev/null || \
        log w "Tailscale: failed to start service"
    else
        log w "Tailscale: app not installed, skip"
    fi
else
    log i "Tailscale: persist.remote.tailscale.enable != 1, skip"
fi

# ============================================================
# 5. netfilter 修复：让 192.168.1.0/24 桥接 IPv4 正常二层转发
#    依据 docs/RK3576-NETFILTER-FIX-TASK.md：现场 ARP 通、所有 IPv4 被丢，
#    怀疑 br_netfilter 使桥接 IPv4 经过 iptables 后被 DROP（ARP 非 IP 不过 iptables）。
#    约束：不动 wlan0 / 192.168.0.x，不执行 iptables -F/-X，仅最小定向改动。
# ============================================================
log i "netfilter: applying bridge IPv4 forward fix"
# 方案一（首选）：桥接 IPv4 绕过 iptables（仅当 br_netfilter 已加载，/proc/sys/net/bridge 存在）
if [ -d /proc/sys/net/bridge ]; then
    echo 0 > /proc/sys/net/bridge/bridge-nf-call-iptables 2>/dev/null || true
    echo 0 > /proc/sys/net/bridge/bridge-nf-call-ip6tables 2>/dev/null || true
    log i "netfilter: bridge-nf-call-iptables=$(cat /proc/sys/net/bridge/bridge-nf-call-iptables 2>/dev/null)"
else
    log i "netfilter: /proc/sys/net/bridge absent (br_netfilter not loaded), skip scheme-1"
fi
# 方案二（兜底）：按网段放行同网段转发。幂等：先 -C 检查，已存在则不重复插入。
if command -v iptables >/dev/null 2>&1; then
    if ! iptables -C FORWARD -s 192.168.1.0/24 -d 192.168.1.0/24 -j ACCEPT 2>/dev/null; then
        iptables -I FORWARD 1 -s 192.168.1.0/24 -d 192.168.1.0/24 -j ACCEPT 2>/dev/null && \
            log i "netfilter: iptables FORWARD accept 192.168.1.0/24 added" || \
            log w "netfilter: iptables insert failed (nft-only?)"
    fi
fi
# nftables 兜底（Android 14 多数已切 nft；inet filter 表不存在时静默忽略）
if command -v nft >/dev/null 2>&1; then
    nft insert rule inet filter forward ip saddr 192.168.1.0/24 ip daddr 192.168.1.0/24 accept 2>/dev/null && \
        log i "netfilter: nft forward accept 192.168.1.0/24 added" || true
fi

# ============================================================
# 6. 输出当前网络状态（方便排查）
# ============================================================
sleep 3
log i "=== network status ==="
for iface in wlan0 eth0 eth1 br0 wwan0 tailscale0; do
    if [ -e "/sys/class/net/$iface" ]; then
        ip=$(ip addr show "$iface" 2>/dev/null | grep 'inet ' | awk '{print $2}' | cut -d/ -f1 | head -1)
        log i "  $iface: ${ip:-<no ipv4>}"
    fi
done

log i "=== remote-desktop setup done ==="
exit 0
