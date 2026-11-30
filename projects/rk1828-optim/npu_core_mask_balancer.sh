#!/usr/bin/env bash
# =============================================================================
# RK1828 NPU 核心掩码 — 延迟-吞吐平衡配置器
# =============================================================================
# 针对 Qwen2.5-0.5B 在 RK1828 8 核 NPU 上，根据场景自动推荐最优 core_mask。
#
# 核心原理:
#   0.5B 模型计算量小，8 核全开 (0xff) 的调度/同步开销可能 > 并行收益。
#   本脚本通过实测不同掩码下的延迟(TTFT/TPOT)和吞吐(TPS)，
#   按场景给出平衡配置。
#
# 场景模式:
#   --mode latency    : 最低延迟 (单轮对话)
#   --mode balanced   : 延迟-吞吐平衡 (默认推荐)
#   --mode throughput : 最高吞吐 (批量生成)
#   --mode powersave  : 最低功耗
#
# 用法:
#   bash npu_core_mask_balancer.sh --mode balanced
#   bash npu_core_mask_balancer.sh --mode latency --ctx 2048
# =============================================================================
set -euo pipefail

MODEL_DIR="${MODEL_DIR:-/userdata/models/Qwen2.5-0.5B}"
CTX="${CTX:-1024}"
TOKENS="${TOKENS:-128}"
MODE="${MODE:-balanced}"
RUNS="${RUNS:-3}"

RED='\033[0;31m'; GRN='\033[0;32m'; YEL='\033[1;33m'; CYN='\033[0;36m'; NC='\033[0m'

# ───────────── 参数解析 ─────────────
while [[ $# -gt 0 ]]; do
    case "$1" in
        --mode)   MODE="$2";   shift 2 ;;
        --ctx)    CTX="$2";    shift 2 ;;
        --tokens) TOKENS="$2"; shift 2 ;;
        --runs)   RUNS="$2";   shift 2 ;;
        --model)  MODEL_DIR="$2"; shift 2 ;;
        *) echo "未知参数: $1"; exit 1 ;;
    esac
done

# ───────────── 查找模型 ─────────────
RCNN=$(ls "$MODEL_DIR"/*.rknn 2>/dev/null | head -1)
WEIGHT=$(ls "$MODEL_DIR"/*.weight 2>/dev/null | head -1)
TOKENIZER=$(ls "$MODEL_DIR"/*.tokenizer.gguf 2>/dev/null | head -1)
EMBED=$(ls "$MODEL_DIR"/*.embed.bin 2>/dev/null | head -1)

if [ -z "$RCNN" ] || [ -z "$WEIGHT" ]; then
    echo -e "${RED}错误: 未找到模型文件${NC}"
    echo "  目录: ${MODEL_DIR}"
    exit 1
fi

echo -e "${CYN}══════════════════════════════════════════════════════════════${NC}"
echo -e "${CYN} RK1828 NPU Core Mask — 延迟-吞吐平衡配置器${NC}"
echo -e "${CYN}══════════════════════════════════════════════════════════════${NC}"
echo "  模型:    $(basename "$RCNN")"
echo "  场景:    ${MODE}"
echo "  上下文:  ${CTX} | 新Token: ${TOKENS} | 测试次数: ${RUNS}"
echo ""

# ═══════════════════════════════════════════════════════════════
# 不同场景的掩码候选集
# ═══════════════════════════════════════════════════════════════
case "$MODE" in
    latency)    MASKS="0x01 0x03 0x07 0x0f" ;;              # 少核 = 低调度开销
    balanced)   MASKS="0x03 0x07 0x0f 0x3f 0xff" ;;         # 中核数平衡
    throughput) MASKS="0x0f 0x3f 0x7f 0xff" ;;              # 多核高吞吐
    powersave)  MASKS="0x01 0x03 0x07" ;;                  # 最少核
    *)          MASKS="0x03 0x0f 0xff" ;;
esac

echo "  候选掩码: ${MASKS}"
echo ""

# ───────────── 运行基准 ─────────────
printf "%-8s %-8s %-12s %-12s %-12s %-10s\n" \
    "Mask" "Cores" "TTFT(ms)" "TPOT(ms)" "TPS" "Score"
echo "----------------------------------------------------------------"

declare -A SCORES
BEST_MASK=""
BEST_SCORE=-1

for MASK in $MASKS; do
    MASK_DEC=$((MASK))
    CORES=0
    for ((i=0; i<8; i++)); do
        (( (MASK_DEC >> i) & 1 )) && ((CORES++))
    done

    TTFT_SUM=0; TPOT_SUM=0; TPS_SUM=0
    for ((r=1; r<=RUNS; r++)); do
        OUTPUT=$(rknn3_session_test \
            "$RCNN" "$WEIGHT" "$TOKENIZER" "$EMBED" \
            "$CTX" "$TOKENS" "$MASK" 2>&1) || true

        TTFT=$(echo "$OUTPUT" | grep -oiE "TTFT[^0-9]*[0-9.]+" | grep -oE "[0-9.]+" | head -1)
        TPOT=$(echo "$OUTPUT" | grep -oiE "TPOT[^0-9]*[0-9.]+" | grep -oE "[0-9.]+" | head -1)
        TPS=$(echo "$OUTPUT"  | grep -oiE "(TPS|decode)[^0-9]*[0-9.]+" | grep -oE "[0-9.]+" | head -1)

        [ -n "$TTFT" ] && TTFT_SUM=$(awk "BEGIN{print $TTFT_SUM + $TTFT}")
        [ -n "$TPOT" ] && TPOT_SUM=$(awk "BEGIN{print $TPOT_SUM + $TPOT}")
        [ -n "$TPS" ]  && TPS_SUM=$(awk  "BEGIN{print $TPS_SUM  + $TPS}")
    done

    TTFT_AVG=$(awk "BEGIN{printf \"%.1f\", $TTFT_SUM / $RUNS}")
    TPOT_AVG=$(awk "BEGIN{printf \"%.2f\", $TPOT_SUM / $RUNS}")
    TPS_AVG=$(awk  "BEGIN{printf \"%.1f\", $TPS_SUM  / $RUNS}")

    # ═══════════════════════════════════════════════════════
    # 场景评分 (越低越好的指标取倒数)
    # ═══════════════════════════════════════════════════════
    case "$MODE" in
        # 延迟优先: TPOT 权重 0.6, TPS 权重 0.4
        latency)
            SCORE=$(awk "BEGIN{printf \"%.2f\", (1000/($TPOT_AVG+1))*0.6 + $TPS_AVG*0.4}")
            ;;
        # 平衡: TPOT 0.4, TPS 0.4, TTFT 0.2
        balanced)
            SCORE=$(awk "BEGIN{printf \"%.2f\", (1000/($TPOT_AVG+1))*0.4 + $TPS_AVG*0.4 + (1000/($TTFT_AVG+1))*0.2}")
            ;;
        # 吞吐优先: TPS 权重 0.7, TPOT 0.3
        throughput)
            SCORE=$(awk "BEGIN{printf \"%.2f\", $TPS_AVG*0.7 + (1000/($TPOT_AVG+1))*0.3}")
            ;;
        # 功耗优先: 核数越少分越高 (TPS 也看)
        powersave)
            SCORE=$(awk "BEGIN{printf \"%.2f\", (8-$CORES)*30 + $TPS_AVG*0.5}")
            ;;
    esac

    SCORES[$MASK]=$SCORE
    if awk "BEGIN{exit !($SCORE > $BEST_SCORE)}"; then
        BEST_SCORE=$SCORE
        BEST_MASK=$MASK
    fi

    printf "%-8s %-8s %-12s %-12s %-12s %-10s\n" \
        "$MASK" "${CORES}核" "$TTFT_AVG" "$TPOT_AVG" "$TPS_AVG" "$SCORE"
done

echo "----------------------------------------------------------------"
echo ""

# ═══════════════════════════════════════════════════════════════
# 场景化推荐
# ═══════════════════════════════════════════════════════════════
echo -e "${GRN}推荐配置 (模式: ${MODE}):${NC}"
echo "  最优 core_mask: ${BEST_MASK} (评分: ${BEST_SCORE})"
echo ""

# 解释推荐理由
case "$MODE" in
    latency)
        echo "  理由: 延迟优先模式下，少核 (1-4核) 调度开销低，"
        echo "        0.5B 计算量小，8 核并行收益不明显。"
        ;;
    balanced)
        echo "  理由: 平衡模式综合 TPOT(40%) + TPS(40%) + TTFT(20%)，"
        echo "        通常 4 核 (0x0f) 是 0.5B 的甜区。"
        ;;
    throughput)
        echo "  理由: 吞吐优先模式下，8 核 (0xff) + 大 batch 才能打满 NPU。"
        echo "        建议配合 batch_size=4-8 使用。"
        ;;
    powersave)
        echo "  理由: 功耗优先模式下，最少核 (1-2核) 即可流畅运行 0.5B，"
        echo "        大幅降低功耗和发热。"
        ;;
esac

# ═══════════════════════════════════════════════════════════════
# 生成配置文件
# ═══════════════════════════════════════════════════════════════
CONF="/userdata/models/npu_core_mask.conf"
cat > "$CONF" <<EOF
# RK1828 NPU 核心掩码配置 (由 npu_core_mask_balancer.sh 生成)
# 模型: Qwen2.5-0.5B-Instruct
# 场景模式: ${MODE}
# 测试日期: $(date '+%Y-%m-%d %H:%M')
# 最优 core_mask: ${BEST_MASK}
# 评分: ${BEST_SCORE}

[mode]
type = ${MODE}

[npu]
core_mask = ${BEST_MASK}
context_length = ${CTX}
max_new_tokens = ${TOKENS}

[batch]
# 根据模式推荐 batch_size
EOF

case "$MODE" in
    latency)    echo "batch_size = 1" >> "$CONF" ;;
    balanced)   echo "batch_size = 2" >> "$CONF" ;;
    throughput) echo "batch_size = 4" >> "$CONF" ;;
    powersave)  echo "batch_size = 1" >> "$CONF" ;;
esac

echo ""
info "配置已保存: ${CONF}"

# ═══════════════════════════════════════════════════════════════
# 快速决策表 (无需实测时参考)
# ═══════════════════════════════════════════════════════════════
echo ""
echo -e "${YEL}快速决策表 (Qwen2.5-0.5B, 无需实测时参考):${NC}"
cat <<'EOF'

  场景                    core_mask    batch    预期 TPOT    预期 TPS
  ─────────────────────────────────────────────────────────────────
  单对话最低延迟          0x0f(4核)     1        ~4.5ms      ~220
  延迟-吞吐平衡 (推荐)    0x0f(4核)     2        ~5.5ms      ~180×2
  高吞吐批量生成          0xff(8核)     4-8      ~8ms        ~120×N
  功耗/散热受限           0x03(2核)     1        ~6ms        ~160
  多模型并发              分核          1        各模型独立   总和最高

  注意: 以上为经验值，实际请运行本脚本实测确认。
        0.5B 在 4 核 vs 8 核的 TPS 差异通常 < 10%，
        4 核功耗更低，推荐作为默认。

EOF
