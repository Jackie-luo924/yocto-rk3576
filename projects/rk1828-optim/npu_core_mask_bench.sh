#!/usr/bin/env bash
# =============================================================================
# RK1828 NPU 核心掩码基准测试 (Qwen2.5-0.5B)
# =============================================================================
# 目标: 找到 0.5B 模型在 8 核 NPU 上的最优 core_mask
#
# RK1828 有 8 个 NPU 核，core_mask 用 8-bit 位图控制:
#   0xff = 11111111 = 全部 8 核
#   0x0f = 00001111 = 前 4 核
#   0x03 = 00000011 = 前 2 核
#   0x01 = 00000001 = 仅 1 核
#
# 核心洞察: 0.5B 模型太小，8 核全开可能因调度开销反而比 4 核慢。
# 本脚本逐一测试各掩码下的 TTFT / TPOT / TPS，找出最优值。
#
# 用法:
#   bash npu_core_mask_bench.sh                              # 测试全部掩码
#   bash npu_core_mask_bench.sh --masks "0xff 0x0f 0x03"     # 指定掩码
#   bash npu_core_mask_bench.sh --ctx 2048 --tokens 256      # 自定义参数
# =============================================================================
set -euo pipefail

# ───────────── 默认参数 ─────────────
MODEL_DIR="${MODEL_DIR:-/userdata/models/Qwen2.5-0.5B}"
CTX="${CTX:-1024}"
TOKENS="${TOKENS:-128}"
MASKS="${MASKS:-0x01 0x03 0x07 0x0f 0x1f 0x3f 0x7f 0xff}"
RUNS="${RUNS:-3}"              # 每个掩码测几次取平均

RED='\033[0;31m'; GRN='\033[0;32m'; YEL='\033[1;33m'; CYN='\033[0;36m'; NC='\033[0m'

# ───────────── 参数解析 ─────────────
while [[ $# -gt 0 ]]; do
    case "$1" in
        --masks)   MASKS="$2";  shift 2 ;;
        --ctx)     CTX="$2";    shift 2 ;;
        --tokens)  TOKENS="$2"; shift 2 ;;
        --runs)    RUNS="$2";   shift 2 ;;
        --model)   MODEL_DIR="$2"; shift 2 ;;
        *) echo "未知参数: $1"; exit 1 ;;
    esac
done

# ───────────── 查找模型文件 ─────────────
RCNN=$(ls "$MODEL_DIR"/*.rknn 2>/dev/null | head -1)
WEIGHT=$(ls "$MODEL_DIR"/*.weight 2>/dev/null | head -1)
TOKENIZER=$(ls "$MODEL_DIR"/*.tokenizer.gguf 2>/dev/null | head -1)
EMBED=$(ls "$MODEL_DIR"/*.embed.bin 2>/dev/null | head -1)

if [ -z "$RCNN" ] || [ -z "$WEIGHT" ]; then
    echo -e "${RED}错误: 未找到模型文件 (需 .rknn + .weight)${NC}"
    echo "  模型目录: ${MODEL_DIR}"
    echo "  可用 --model /path/to/models 指定"
    exit 1
fi

echo -e "${CYN}══════════════════════════════════════════════════════════════${NC}"
echo -e "${CYN} RK1828 NPU Core Mask Benchmark — Qwen2.5-0.5B${NC}"
echo -e "${CYN}══════════════════════════════════════════════════════════════${NC}"
echo "  模型:     $(basename "$RCNN")"
echo "  上下文:   ${CTX}"
echo "  新Token:  ${TOKENS}"
echo "  测试次数: ${RUNS}/掩码"
echo "  掩码列表: ${MASKS}"
echo ""

# ───────────── 表头 ─────────────
printf "%-8s %-10s %-12s %-12s %-12s %-10s %-10s\n" \
    "Mask" "Cores" "TTFT(ms)" "TPOT(ms)" "TPS" "NPU%" "Mem(MB)"
echo "------------------------------------------------------------------------"

BEST_TPS=0
BEST_MASK=""

for MASK in $MASKS; do
    # 计算核心数
    MASK_DEC=$((MASK))
    CORES=0
    for ((i=0; i<8; i++)); do
        (( (MASK_DEC >> i) & 1 )) && ((CORES++))
    done

    TTFT_SUM=0; TPOT_SUM=0; TPS_SUM=0
    NPU_PEAK=0; MEM_PEAK=0

    for ((r=1; r<=RUNS; r++)); do
        # 运行推理并捕获输出
        OUTPUT=$(rknn3_session_test \
            "$RCNN" "$WEIGHT" "$TOKENIZER" "$EMBED" \
            "$CTX" "$TOKENS" "$MASK" 2>&1) || true

        # 解析性能指标 (字段名以 RKNN3 实际输出为准，做兼容匹配)
        TTFT=$(echo "$OUTPUT" | grep -oiE "TTFT[^0-9]*[0-9.]+" | grep -oE "[0-9.]+" | head -1)
        TPOT=$(echo "$OUTPUT" | grep -oiE "TPOT[^0-9]*[0-9.]+" | grep -oE "[0-9.]+" | head -1)
        TPS=$(echo "$OUTPUT"  | grep -oiE "(TPS|decode)[^0-9]*[0-9.]+" | grep -oE "[0-9.]+" | head -1)

        # 用 rknn-smi 采样 NPU 利用率和内存
        SMI=$(rknn-smi info 2>/dev/null || true)
        NPU=$(echo "$SMI" | grep -oE "[0-9]+ *%" | head -1 | grep -oE "[0-9]+")
        MEM=$(echo "$SMI" | grep -oE "[0-9]+ */ *5120" | head -1 | grep -oE "^[0-9]+")

        # 累加 (跳过解析失败的)
        [ -n "$TTFT" ] && TTFT_SUM=$(awk "BEGIN{print $TTFT_SUM + $TTFT}")
        [ -n "$TPOT" ] && TPOT_SUM=$(awk "BEGIN{print $TPOT_SUM + $TPOT}")
        [ -n "$TPS" ]  && TPS_SUM=$(awk  "BEGIN{print $TPS_SUM  + $TPS}")
        [ -n "$NPU" ]  && [ "$NPU" -gt "$NPU_PEAK" ] && NPU_PEAK=$NPU
        [ -n "$MEM" ]  && [ "$MEM" -gt "$MEM_PEAK" ] && MEM_PEAK=$MEM
    done

    # 求平均
    TTFT_AVG=$(awk "BEGIN{printf \"%.1f\", $TTFT_SUM / $RUNS}")
    TPOT_AVG=$(awk "BEGIN{printf \"%.2f\", $TPOT_SUM / $RUNS}")
    TPS_AVG=$(awk  "BEGIN{printf \"%.1f\", $TPS_SUM  / $RUNS}")

    # 标记最优
    MARK=""
    if awk "BEGIN{exit !($TPS_AVG > $BEST_TPS)}"; then
        BEST_TPS=$TPS_AVG
        BEST_MASK=$MASK
        MARK=" ◀"
    fi

    printf "%-8s %-10s %-12s %-12s %-12s %-10s %-10s%s\n" \
        "$MASK" "${CORES}核" "$TTFT_AVG" "$TPOT_AVG" "$TPS_AVG" \
        "${NPU_PEAK:-?}" "${MEM_PEAK:-?}" "$MARK"
done

echo "------------------------------------------------------------------------"
echo ""
echo -e "${GRN}推荐配置:${NC}"
echo "  最优 core_mask: ${BEST_MASK} (TPS=${BEST_TPS})"
echo ""

# ───────────── 配置建议 ─────────────
echo -e "${YEL}配置建议 (Qwen2.5-0.5B):${NC}"
cat <<'EOF'

  场景              推荐 core_mask    理由
  ─────────────────────────────────────────────────────────
  单请求最低延迟    0x0f (4核) 或     0.5B 计算量小，8核调度开销可能 > 计算收益
                    0xff (8核)        需实测对比，本脚本给出结论

  多请求并发        分核 (如 2 个      避免核争抢，提高总吞吐
                    请求各 0x0f)

  功耗敏感          0x03 (2核)         降功耗，0.5B 仍可流畅

  高吞吐批量        0xff (8核) +       batch 大时 8 核才能打满
                    batch_size=4-8

  实测结论: 运行本脚本后，选 TPS 最高且 TPOT 可接受的掩码。
            通常 0.5B 在 4 核 (0x0f) 和 8 核 (0xff) 之间差异 < 10%，
            推荐用 0x0f 省功耗，或 0xff 追求极限。

EOF

# ───────────── 生成配置文件 ─────────────
CONF="/userdata/models/npu_core_mask.conf"
cat > "$CONF" <<EOF
# RK1828 NPU 核心掩码配置 (由 npu_core_mask_bench.sh 生成)
# 模型: Qwen2.5-0.5B-Instruct
# 测试日期: $(date '+%Y-%m-%d %H:%M')
# 最优 core_mask: ${BEST_MASK}
# 对应 TPS: ${BEST_TPS}

npu_core_mask = ${BEST_MASK}
context_length = ${CTX}
max_new_tokens = ${TOKENS}
EOF
echo -e "配置已保存: ${CONF}"
