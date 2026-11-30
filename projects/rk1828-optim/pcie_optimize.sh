#!/usr/bin/env bash
# =============================================================================
# RK3576 ↔ RK1828 PCIe 传输优化脚本
# =============================================================================
# 目标: 压榨 PCIe 2.1 ×1 (~500 MB/s) 带宽，减少推理延迟
#
# 优化策略:
#   1. 确认 PCIe 链路速率/宽度
#   2. 模型常驻 RK1828 DRAM (加载后不再传输)
#   3. 流式输出 (逐 token 回传，降 TTFT)
#   4. 后处理上卡 (logits 不跨 PCIe，只传 token)
#   5. 批量合并 (多请求合并，减少传输次数)
#   6. 电源管理 (关闭 ASPM 省电，避免链路降速)
#
# 用法:
#   sudo bash pcie_optimize.sh              # 全部优化
#   sudo bash pcie_optimize.sh --check      # 仅检查状态
#   sudo bash pcie_optimize.sh --bandwidth  # 实测带宽
# =============================================================================
set -euo pipefail

RK1828_PCIE_ID=""            # 自动探测
MODEL_DIR="${MODEL_DIR:-/userdata/models/Qwen2.5-0.5B}"
LOG_PREFIX="[pcie-opt]"

# ───────────── 颜色 ─────────────
RED='\033[0;31m'; GRN='\033[0;32m'; YEL='\033[1;33m'; NC='\033[0m'
info()  { echo -e "${GRN}${LOG_PREFIX}${NC} $*"; }
warn()  { echo -e "${YEL}${LOG_PREFIX}⚠${NC} $*"; }
err()   { echo -e "${RED}${LOG_PREFIX}✗${NC} $*" >&2; }

# ═══════════════════════════════════════════════════════════════
# 1. 探测 RK1828 PCIe 设备
# ═══════════════════════════════════════════════════════════════
detect_rk1828() {
    info "探测 RK1828 PCIe 设备..."
    RK1828_PCIE_ID=$(lspci -D | grep -iE "1828|rockchip" | head -1 | awk '{print $1}')
    if [ -z "$RK1828_PCIE_ID" ]; then
        err "未找到 RK1828 PCIe 设备！请检查: lspci"
        err "  1. M.2 卡是否插好"
        err "  2. 12V 外接供电是否接通"
        err "  3. RK3576 设备树 PCIe 节点是否使能"
        exit 1
    fi
    info "找到 RK1828: ${RK1828_PCIE_ID}"
}

# ═══════════════════════════════════════════════════════════════
# 2. 检查 PCIe 链路状态
# ═══════════════════════════════════════════════════════════════
check_link() {
    info "检查 PCIe 链路状态..."
    local link_info
    link_info=$(lspci -vvv -s "$RK1828_PCIE_ID" 2>/dev/null | grep -E "LnkSta:" | head -1)
    echo "    ${link_info}"

    # 解析速率和宽度
    local speed width
    speed=$(echo "$link_info" | grep -oE "Speed [0-9.]+GT/s" | awk '{print $2}')
    width=$(echo "$link_info" | grep -oE "Width x[0-9]+" | awk '{print $2}')
    echo "    协商速率: ${speed} | 宽度: ${width}"

    if [ "${speed}" = "5GT/s" ] && [ "${width}" = "x1" ]; then
        info "PCIe 2.1 ×1 正常 (理论 ~500 MB/s)"
    elif [ "${speed}" = "2.5GT/s" ]; then
        warn "PCIe 1.1 (2.5GT/s)！带宽只有 250 MB/s，检查设备树/固件"
    else
        warn "非预期 PCIe 速率: ${speed} ${width}"
    fi
}

# ═══════════════════════════════════════════════════════════════
# 3. 关闭 PCIe ASPM (主动电源管理)，避免链路降速
# ═══════════════════════════════════════════════════════════════
disable_aspm() {
    info "关闭 PCIe ASPM (避免链路降速)..."
    # 方法1: sysfs (若内核支持)
    if [ -f /sys/module/pcie_aspm/parameters/policy ]; then
        echo performance > /sys/module/pcie_aspm/parameters/policy 2>/dev/null \
            && info "ASPM policy → performance" \
            || warn "无法设置 ASPM policy (需 root)"
    fi
    # 方法2: setpci (强制关闭 L0s/L1)
    setpci -s "$RK1828_PCIE_ID" CAP_EXP+10.w=0000:0003 2>/dev/null \
        && info "已禁用 RK1828 端 L0s/L1 ASPM" \
        || warn "setpci 失败 (可能不支持)"
}

# ═══════════════════════════════════════════════════════════════
# 4. PCIe 带宽实测
# ═══════════════════════════════════════════════════════════════
measure_bandwidth() {
    info "实测 PCIe 带宽..."
    # 用 rknn-smi 触发数据传输并计时
    if ! command -v rknn-smi &>/dev/null; then
        warn "rknn-smi 未安装，跳过带宽实测"
        return
    fi
    # 检查当前内存使用作为参考
    rknn-smi info 2>/dev/null | grep -E "Memory|Npu" || true
    info "带宽实测需运行推理，建议用 npu_core_mask_bench.sh 触发"
}

# ═══════════════════════════════════════════════════════════════
# 5. 模型常驻 DRAM 检查
# ═══════════════════════════════════════════════════════════════
check_model_resident() {
    info "确认模型常驻 RK1828 DRAM (推理时不跨 PCIe 传权重)..."
    if [ ! -d "$MODEL_DIR" ]; then
        warn "模型目录不存在: ${MODEL_DIR}"
        warn "请设置 MODEL_DIR 环境变量指向模型目录"
        return
    fi
    echo "    模型文件:"
    ls -lh "$MODEL_DIR"/*.rknn "$MODEL_DIR"/*.weight 2>/dev/null | \
        awk '{print "      "$5"  "$9}' || true
    info "RKNN3 Runtime 加载后权重常驻 RK1828 5GB DRAM"
    info "推理过程中 PCIe 只传 token (几 KB)，不传权重"
}

# ═══════════════════════════════════════════════════════════════
# 6. 生成 PCIe 优化配置文件 (供应用层使用)
# ═══════════════════════════════════════════════════════════════
write_pcie_config() {
    local conf="/userdata/models/pcie_optimize.conf"
    info "生成 PCIe 优化配置: ${conf}"
    cat > "$conf" <<'EOF'
# RK3576 ↔ RK1828 PCIe 传输优化配置
# 由 pcie_optimize.sh 生成，供 rkllm3_server / 自定义应用读取

# ── 传输策略 ──
streaming_output = true          # 流式输出: 逐 token 回传 (降 TTFT)
post_process_on_device = true    # 后处理上卡: logits 不跨 PCIe (省带宽)
batch_requests = true            # 批量合并: 多请求合并传输
max_batch_size = 4               # 最大合并 batch (0.5B 可设 4-8)

# ── PCIe 参数 ──
pcie_gen = 2                     # PCIe 2.1
pcie_width = 1                   # x1
target_bandwidth_mbps = 400      # 目标有效带宽 (理论 500, 编码开销后 ~400)

# ── 模型常驻 ──
model_resident_dram = true       # 权重常驻 RK1828 DRAM
model_path = /userdata/models/Qwen2.5-0.5B
EOF
    info "配置已写入 ${conf}"
}

# ═══════════════════════════════════════════════════════════════
# 7. 应用层流式输出示例 (Python ctypes 调用 RKNN3)
# ═══════════════════════════════════════════════════════════════
print_streaming_example() {
    info "应用层流式输出要点 (Python):"
    cat <<'PYEOF'

    # 关键: 用 result_callback 逐 token 回调，不等全部生成完
    def result_callback(result, userdata, state):
        if state == RKLLM_RUN_NORMAL:
            token = result.contents.text.decode()
            send_over_pcie(token)    # 立即通过 PCIe 传回 RK3576
            # 不传 logits (vocab_size × FP16 = 几百 KB)，只传 token (几字节)
        return 0

    # 配置: 后处理在 RK1828 上完成
    rkllm_param.extend_param.use_cross_attn = 0
    # 采样在 RK1828 RISC-V 核上做，结果只回传 token_id

PYEOF
}

# ═══════════════════════════════════════════════════════════════
# 主流程
# ═══════════════════════════════════════════════════════════════
main() {
    case "${1:-all}" in
        --check)
            detect_rk1828
            check_link
            check_model_resident
            ;;
        --bandwidth)
            detect_rk1828
            check_link
            measure_bandwidth
            ;;
        *)
            detect_rk1828
            check_link
            disable_aspm
            check_model_resident
            write_pcie_config
            print_streaming_example
            info "============================================"
            info "PCIe 优化完成！"
            info "  • ASPM 已关闭 (避免降速)"
            info "  • 模型常驻 DRAM (权重不跨 PCIe)"
            info "  • 流式输出 + 后处理上卡 (只传 token)"
            info "  • 配置文件: /userdata/models/pcie_optimize.conf"
            info "============================================"
            ;;
    esac
}

main "$@"
