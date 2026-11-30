#!/system/bin/sh
#
# eavb-bridge-setup.sh — RK3576 三设备局域网 L2 桥接初始化
#
# 依据 PLAN01：RK3576 用两个网口（eth0 ↔ Jetson, eth1 ↔ STM32）组成
# 单网段 192.168.1.0/24 的 L2 桥接局域网，保持既有 Jetson↔STM32 业务
# （micro-ROS/PPST/HBTB/OTA）不变，并支持 eAVB 双向音频。
#
# 拓扑：
#   Jetson (.1) — eth0 — [RK3576 br0 .2] — eth1 — STM32 (.10)
#
# 关键点：
#   - br0 = eth0 + eth1，IP 192.168.1.2/24
#   - gPTP (ptp4l slave) 与 AVTP 数据面绑定物理口 eth0（非 br0），
#     以保留硬件时间戳并避免桥内回环（PLAN01 §4.3）
#   - 脚本幂等，可重复执行
#
# 日志：logcat -s eavb-bridge

set -u

TAG="eavb-bridge"
BR_IF="br0"
PHY_IFS="eth0 eth1"
BR_IP="192.168.1.2"
BR_MASK="255.255.255.0"
BR_CIDR="192.168.1.2/24"
# eAVB 数据面 / gPTP 绑定的物理口（面向 Jetson）
EAVB_IF="eth0"

# 等待物理网口出现（内核 stmmac 驱动加载 + PHY 初始化需要时间）
wait_for_iface() {
    local ifname="$1"
    local tries=0
    while [ ! -e "/sys/class/net/${ifname}" ]; do
        tries=$((tries + 1))
        if [ "$tries" -ge 60 ]; then
            log -t "$TAG" -p w "timeout waiting for ${ifname}, giving up"
            return 1
        fi
        sleep 1
    done
    return 0
}

# 安全地执行命令并记录日志
run() {
    log -t "$TAG" -p i "exec: $*"
    "$@" 2>&1 | while IFS= read -r line; do
        log -t "$TAG" -p i "$line"
    done
}

log -t "$TAG" -p i "=== eAVB L2 bridge setup start ==="

# 1. 等待所有物理网口就绪
for ifn in $PHY_IFS; do
    if ! wait_for_iface "$ifn"; then
        log -t "$TAG" -p e "interface $ifn not found, abort"
        exit 1
    fi
    log -t "$TAG" -p i "interface $ifn ready"
done

# 2. 停止 Android dhcpcd 对 eth0/eth1 的管理（避免 DHCP 抢占静态 IP）
#    这些服务由 EthernetService 触发；此处仅停止已运行的实例。
for svc in dhcpcd_eth0 iprenew_eth0 dhcpcd_eth1 iprenew_eth1; do
    if getprop init.svc."$svc" | grep -q running; then
        setprop ctl.stop "$svc"
        log -t "$TAG" -p i "stopped $svc"
    fi
done

# 3. 清理物理口上可能已有的 IP 地址与配置（幂等）
for ifn in $PHY_IFS; do
    run ip addr flush dev "$ifn" 2>/dev/null
    run ip link set "$ifn" down 2>/dev/null
    # 若已被加入其它桥，先脱离
    local_master=$(cat "/sys/class/net/${ifn}/master" 2>/dev/null)
    if [ -n "$local_master" ] && [ "$local_master" != "$BR_IF" ]; then
        run ip link set "$ifn" nomaster 2>/dev/null
    fi
done

# 4. 创建/复用桥 br0
if [ ! -e "/sys/class/net/${BR_IF}" ]; then
    run ip link add name "$BR_IF" type bridge
else
    log -t "$TAG" -p i "bridge $BR_IF already exists, reusing"
fi

# 通过 sysfs 配置桥属性（比 ip link set type bridge 更兼容 toybox）
# 关闭 STP：两设备点对点，无需生成树，减少收敛延迟与泛洪
if [ -e "/sys/class/net/${BR_IF}/bridge/stp_state" ]; then
    echo 0 > "/sys/class/net/${BR_IF}/bridge/stp_state" 2>/dev/null
fi
# forward_delay 设为 0，端口立即可转发
if [ -e "/sys/class/net/${BR_IF}/bridge/forward_delay" ]; then
    echo 0 > "/sys/class/net/${BR_IF}/bridge/forward_delay" 2>/dev/null
fi

# 5. 将物理口加入 br0
for ifn in $PHY_IFS; do
    current_master=$(cat "/sys/class/net/${ifn}/master" 2>/dev/null)
    if [ "$current_master" != "$BR_IF" ]; then
        run ip link set "$ifn" master "$BR_IF"
    fi
done

# 6. 清空 br0 已有地址并设置静态 IP
run ip addr flush dev "$BR_IF" 2>/dev/null
run ip addr add "$BR_CIDR" broadcast 192.168.1.255 dev "$BR_IF"

# 6b. ★ Android 策略路由（关键）：直连路由补进 local_network 表
#     Android 的 ip rule 对普通流量只查 legacy_system/legacy_network/local_network
#     三个表、不查 main；缺此步 RK3576 ping 报 "Network is unreachable"。
#     先删后加保证幂等（重复执行不报 File exists）。
run ip route del 192.168.1.0/24 dev "$BR_IF" table local_network 2>/dev/null
run ip route add 192.168.1.0/24 dev "$BR_IF" src "$BR_IP" table local_network

# 7. 启用所有接口
run ip link set "$BR_IF" up
for ifn in $PHY_IFS; do
    run ip link set "$ifn" up
done

# 8. 关闭 br0 上不必要的 IPv6 自动配置（静态网络）
run sysctl -w net.ipv6.conf.${BR_IF}.autoconf=0 2>/dev/null
run sysctl -w net.ipv6.conf.${BR_IF}.accept_ra=0 2>/dev/null

# 9. 标记 eAVB 绑定口（供 eavb_agent / ptp4l 读取）
setprop persist.eavb.interface "$EAVB_IF"
setprop persist.eavb.bridge "$BR_IF"
setprop persist.eavb.ip "$BR_IP"

log -t "$TAG" -p i "=== eAVB L2 bridge setup done ==="
log -t "$TAG" -p i "bridge=$BR_IF ip=$BR_CIDR members=$PHY_IFS eavb_if=$EAVB_IF"

exit 0
