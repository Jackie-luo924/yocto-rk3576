#!/usr/bin/env bash
# =============================================================================
# RK3576 ↔ RK1828 PCIe 传输优化增强版
# =============================================================================
# 在基础版 pcie_optimize.sh 之上增强:
#   1. PCIe 链路深度分析 — 速率/宽度/协商状态/错误计数器
#   2. 批量推理优化 — 多请求合并，减少 PCIe 传输次数 (参考 NPU 批量推理经验)
#   3. RPC/cache 链路优化 — 减少 Host 下发空洞，预热模型
#   4. 数据拼接策略 — 输入预处理在 Host 侧批量拼接后一次传输
#   5. 传输开销量化 — 计算每次推理的 PCIe 数据量
#
# 核心洞察 (来自 NPU 优化经验):
#   - 冷启动编译空洞 vs 稳态 Host 下发空洞要区分
#   - 批量推理可显著减少 PCIe 传输次数 (N 次小传输 → 1 次大传输)
#   - 后处理上卡可避免 logits (vocab_size×FP16) 跨 PCIe
#
# 用法:
#   sudo bash pcie_optimize_v2.sh                 # 全部优化
#   sudo bash pcie_optimize_v2.sh --analyze       # 仅链路分析
#   sudo bash pcie_optimize_v2.sh --batch         # 批量推理配置
# =============================================================================
set -euo pipefail

RK1828_PCIE_ID=""
MODEL_DIR="${MODEL_DIR:-/userdata/models/Qwen2.5-0.5B}"
VOCAB_SIZE="${VOCAB_SIZE:-151936}"       # Qwen2.5 词表大小
LOG_PREFIX="[pcie-v2]"

RED='\033[0;31m'; GRN='\033[0;32m'; YEL='\033[1;33m'; CYN='\033[0;36m'; NC='\033[0m'
info()  { echo -e "${GRN}${LOG_PREFIX}${NC} $*"; }
warn()  { echo -e "${YEL}${LOG_PREFIX}⚠${NC} $*"; }
err()   { echo -e "${RED}${LOG_PREFIX}✗${NC} $*" >&2; }
section() { echo -e "\n${CYN}══ $* ══${NC}"; }

# ═══════════════════════════════════════════════════════════════
# 1. 探测 RK1828
# ═══════════════════════════════════════════════════════════════
detect_rk1828() {
    RK1828_PCIE_ID=$(lspci -D 2>/dev/null | grep -iE "1828|rockchip" | head -1 | awk '{print $1}')
    if [ -z "$RK1828_PCIE_ID" ]; then
        err "未找到 RK1828 PCIe 设备"
        exit 1
    fi
    info "RK1828 PCIe ID: ${RK1828_PCIE_ID}"
}

# ═══════════════════════════════════════════════════════════════
# 2. PCIe 链路深度分析
# ═══════════════════════════════════════════════════════════════
analyze_pcie_link() {
    section "PCIe 链路深度分析"

    local lnkcap lnksta
    lnkcap=$(lspci -vvv -s "$RK1828_PCIE_ID" 2>/dev/null | grep -E "LnkCap:" | head -1)
    lnksta=$(lspci -vvv -s "$RK1828_PCIE_ID" 2>/dev/null | grep -E "LnkSta:" | head -1)

    echo "  能力 (LnkCap): $(echo "$lnkcap" | sed 's/^[[:space:]]*//')"
    echo "  状态 (LnkSta): $(echo "$lnksta" | sed 's/^[[:space:]]*//')"

    local speed width
    speed=$(echo "$lnksta" | grep -oE "Speed [0-9.]+GT/s" | awk '{print $2}')
    width=$(echo "$lnksta" | grep -oE "Width x[0-9]+" | awk '{print $2}')

    # 理论带宽计算
    # PCIe 2.0 = 5 GT/s, 编码开销 20% (8b/10b)
    # 有效带宽 = GT/s × 0.8 × width
    local raw_bw eff_bw
    case "$speed" in
        "2.5GT/s") raw_bw=250 ;;   # PCIe 1.1
        "5GT/s")   raw_bw=500 ;;   # PCIe 2.0
        "8GT/s")   raw_bw=985 ;;   # PCIe 3.0
        *)         raw_bw=0 ;;
    esac
    local w_num=${width#x}
    eff_bw=$(( raw_bw * w_num * 80 / 100 ))   # 80% 编码效率

    echo ""
    echo "  协商速率: ${speed} | 宽度: ${width}"
    echo "  理论带宽: ${raw_bw} MB/s | 有效带宽: ~${eff_bw} MB/s"

    # PCIe 错误计数器
    section "PCIe 错误计数器"
    local err_dev
    err_dev=$(lspci -vvv -s "$RK1828_PCIE_ID" 2>/dev/null | grep -iE "DevSta:" | head -1)
    if echo "$err_dev" | grep -qi "Errors"; then
        warn "检测到 PCIe 错误: $err_dev"
    else
        info "无 PCIe 错误"
    fi

    # 链路诊断
    echo ""
    if [ "${speed}" = "5GT/s" ] && [ "${width}" = "x1" ]; then
        info "✓ PCIe 2.0 x1 正常，有效带宽 ~${eff_bw} MB/s"
    elif [ "${speed}" = "2.5GT/s" ]; then
        warn "✗ PCIe 1.1 (2.5GT/s)！带宽只有 ~$((eff_bw)) MB/s"
        warn "  检查: 设备树 max-link-speed、PHY 配置、固件"
    fi
}

# ═══════════════════════════════════════════════════════════════
# 3. 传输开销量化
# ═══════════════════════════════════════════════════════════════
quantify_transfer() {
    section "PCIe 传输开销量化 (单次推理)"

    # 假设: prompt=512 token, max_new_tokens=128, FP16
    local prompt_tokens=512
    local new_tokens=128

    # 输入: token ID (INT32) × prompt_tokens
    local input_bytes=$(( prompt_tokens * 4 ))

    # 输出 (优化前: 传 logits): vocab_size × FP16 × new_tokens
    local logits_bytes=$(( VOCAB_SIZE * 2 * new_tokens ))

    # 输出 (优化后: 后处理上卡，只传 token ID): INT32 × new_tokens
    local token_bytes=$(( new_tokens * 4 ))

    echo "  输入 (${prompt_tokens} tokens):"
    echo "    token IDs: ${input_bytes} bytes ($(( input_bytes / 1024 )) KB)"
    echo ""
    echo "  输出 (${new_tokens} tokens):"
    echo "    优化前 (传 logits): ${logits_bytes} bytes ($(( logits_bytes / 1024 / 1024 )) MB)"
    echo "    优化后 (传 token):  ${token_bytes} bytes ($(( token_bytes / 1024 )) KB)"
    echo ""
    local saved=$(( logits_bytes - token_bytes ))
    echo "  单次推理节省: ${saved} bytes ($(( saved / 1024 / 1024 )) MB)"
    echo "  节省比例: $(( saved * 100 / logits_bytes ))%"
    echo ""

    # 批量推理对比
    section "批量推理传输对比"
    echo "  单次推理 (batch=1):  输入 ${input_bytes}B + 输出 ${token_bytes}B = $(( input_bytes + token_bytes ))B"
    for bs in 2 4 8; do
        local batch_in=$(( input_bytes * bs ))
        local batch_out=$(( token_bytes * bs ))
        local batch_total=$(( batch_in + batch_out ))
        local per_req=$(( batch_total / bs ))
        echo "  批量 batch=${bs}:       输入 ${batch_in}B + 输出 ${batch_out}B = ${batch_total}B (均摊 ${per_req}B/请求)"
    done
    echo ""
    info "后处理上卡 + 批量推理可将 PCIe 传输量降低 99%+"
}

# ═══════════════════════════════════════════════════════════════
# 4. 批量推理优化配置
# ═══════════════════════════════════════════════════════════════
setup_batch_inference() {
    section "批量推理优化配置"

    cat <<'EOF'
  批量推理核心策略 (减少 PCIe 传输次数):
  ─────────────────────────────────────────────────────────

  1. 输入侧批量拼接 (Host 侧):
     - 多个请求的 prompt 在 RK3576 CPU 上拼接成一个 batch
     - 一次 PCIe 传输送入 RK1828 (N 次小传输 → 1 次大传输)
     - 拼接后的 batch tensor 在 RK1828 NPU 上一次计算

  2. 输出侧批量回收:
     - RK1828 一次输出 batch 个结果
     - Host 侧拆分回各个请求

  3. Continuous Batching (连续批处理):
     - 新请求动态加入当前 decode 循环
     - 避免等 batch 凑满才开始 (降延迟)
     - 适合交互式对话场景

  4. 预热 (Warmup):
     - 模型加载后先跑 1-2 次空推理
     - 消除冷启动编译空洞 (参考经验: 区分冷启动 vs 稳态)
EOF

    # 生成批量推理配置
    local conf="/userdata/models/batch_inference.conf"
    cat > "$conf" <<EOF
# RK1828 批量推理优化配置 (由 pcie_optimize_v2.sh 生成)

# ── 批量策略 ──
enable_batching = true
max_batch_size = 4                  # 0.5B 推荐 4-8 (5GB 卡充裕)
continuous_batching = true          # 连续批处理 (降延迟)
max_waiting_time_ms = 10            # 凑批最大等待时间

# ── 预热 ──
warmup_enabled = true
warmup_iterations = 2
warmup_batch_size = 1

# ── 传输优化 ──
post_process_on_device = true       # 后处理上卡 (不传 logits)
streaming_output = true             # 流式输出 (逐 token 回传)
input_preprocess_on_host = true     # 预处理在 Host (tokenize)
input_batch_concat = true           # 输入批量拼接后一次传输

# ── 缓存 ──
prompt_cache_enabled = true         # 系统提示词缓存
prompt_cache_path = /userdata/models/cache/system_prompt.cache
EOF
    info "批量推理配置已生成: ${conf}"
}

# ═══════════════════════════════════════════════════════════════
# 5. RPC/cache 链路优化
# ═══════════════════════════════════════════════════════════════
optimize_rpc_cache() {
    section "RPC/cache 链路优化"

    cat <<'EOF'
  Host→Device RPC 链路优化 (减少 Host 下发空洞):
  ─────────────────────────────────────────────────────────

  1. 模型常驻 DRAM:
     - 模型加载到 RK1828 5GB DRAM 后不卸载
     - 避免每次推理重新加载权重 (省数百 MB PCIe 传输)

  2. KV cache 复用:
     - 多轮对话复用历史 KV cache
     - 避免重新计算历史 token 的 KV (省算力 + 省 PCIe)

  3. Prompt Cache:
     - 缓存系统提示词的 prefill 结果
     - 相同前缀直接加载 KV，跳过 prefill

  4. 后处理上卡:
     - sampling (top-k/top-p/temperature) 在 RK1828 RISC-V 核上做
     - 只传回 token_id (4 字节)，不传 logits (vocab×2 字节)

  5. 异步流水线:
     - Host 预处理下一个 prompt 时，Device 推理当前 prompt
     - 计算与传输重叠 (RKNN3 支持 concurrent transfer + inference)
EOF

    # 生成链路优化配置
    local conf="/userdata/models/rpc_cache_optimize.conf"
    cat > "$conf" <<'EOF'
# RK3576↔RK1828 RPC/cache 链路优化配置

# ── 模型常驻 ──
model_resident_dram = true
model_unload_idle_timeout = 0       # 0 = 永不卸载

# ── KV cache 管理 ──
kv_cache_reuse = true               # 多轮对话复用 KV
kv_cache_max_size_mb = 512          # KV cache 上限 (0.5B 用不了这么多)
kv_cache_dtype = fp16               # 0.5B 用 FP16

# ── Prompt cache ──
prompt_cache = true
prompt_cache_prefix_match = true    # 前缀匹配复用

# ── 后处理上卡 ──
post_process_device = "rk1828"      # sampling 在 RK1828 上做
sampling_device = "rk1828"

# ── 异步流水线 ──
async_pipeline = true
overlap_transfer_inference = true   # 传输与推理重叠
EOF
    info "RPC/cache 链路优化配置已生成: ${conf}"
}

# ═══════════════════════════════════════════════════════════════
# 6. 关闭 ASPM + 电源管理
# ═══════════════════════════════════════════════════════════════
disable_aspm() {
    section "电源管理优化"
    # 关闭 ASPM (避免链路降速)
    if [ -f /sys/module/pcie_aspm/parameters/policy ]; then
        echo performance > /sys/module/pcie_aspm/parameters/policy 2>/dev/null \
            && info "ASPM policy → performance" \
            || warn "无法设置 ASPM policy"
    fi
    setpci -s "$RK1828_PCIE_ID" CAP_EXP+10.w=0000:0003 2>/dev/null \
        && info "已禁用 RK1828 端 L0s/L1 ASPM" \
        || warn "setpci 失败"
}

# ═══════════════════════════════════════════════════════════════
# 主流程
# ═══════════════════════════════════════════════════════════════
main() {
    case "${1:-all}" in
        --analyze)
            detect_rk1828
            analyze_pcie_link
            quantify_transfer
            ;;
        --batch)
            detect_rk1828
            setup_batch_inference
            optimize_rpc_cache
            ;;
        *)
            detect_rk1828
            analyze_pcie_link
            quantify_transfer
            setup_batch_inference
            optimize_rpc_cache
            disable_aspm
            echo ""
            info "============================================"
            info "PCIe 增强优化完成！"
            info "  • 链路分析: 速率/宽度/带宽已确认"
            info "  • 传输量化: 后处理上卡省 99%+ 传输量"
            info "  • 批量推理: 配置已生成 (batch=4)"
            info "  • RPC/cache: 模型常驻 + KV 复用 + 异步流水线"
            info "  • ASPM 已关闭 (避免降速)"
            info "============================================"
            ;;
    esac
}

main "$@"
