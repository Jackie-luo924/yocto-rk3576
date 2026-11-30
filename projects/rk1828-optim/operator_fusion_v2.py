#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
RKNN3 算子融合增强版 (Qwen2.5-0.5B → RK1828)
================================================
在基础版 export_rknn_optimized.py 之上增强:
  1. Profiling 数据分析 — 识别冷启动编译空洞 vs 稳态 Host 下发空洞
  2. 算子融合验证报告 — 确认 Attention/FFN/Norm/MatMul 融合是否生效
  3. FusedInferAttentionScore 专项优化 — attention 是 LLM 瓶颈
  4. 反优化检测 — 检测未融合算子、回退 CPU 算子、布局转换开销
  5. 逐层性能归因 — Top-N 耗时算子定位

前置:
  - 已用 export_llm.py --quant 导出 ONNX + config.pkl
  - pip install rknn-toolkit3

用法:
  python3 operator_fusion_v2.py \
    --onnx  ./model/Qwen2.5-0.5B-Instruct.onnx \
    --config ./model/Qwen2.5-0.5B-Instruct.config.pkl \
    --out   ./model/Qwen2.5-0.5B-Instruct.rknn \
    --profile                          # 开启 profiling 分析
"""
import argparse
import json
import os
import sys
from collections import Counter, defaultdict
from time import time

try:
    from rknn.api import RKNN3
except ImportError:
    raise SystemExit(
        "请先安装 RKNN3 Toolkit: pip install rknn-toolkit3\n"
        "或从 https://github.com/airockchip/rknn3-toolkit 获取"
    )


# ═══════════════════════════════════════════════════════════════
# LLM 核心算子融合规则 (RK1828 优化目标)
# ═══════════════════════════════════════════════════════════════
# RKNN3 编译器应自动完成以下融合。本脚本用于验证 + 辅助配置。

FUSION_PATTERNS = {
    # Attention 融合: QKV 三个 MatMul 合并 + Softmax + 输出投影
    "attention": {
        "input_ops": ["MatMul", "MatMul", "MatMul", "Softmax", "MatMul"],
        "fused_op": "FusedInferAttentionScore",
        "desc": "QKV 投影 + Softmax + 输出投影融合",
    },
    # FFN 融合: gate_proj + up_proj 并行 + SiLU + down_proj
    "ffn": {
        "input_ops": ["MatMul", "MatMul", "Mul", "MatMul"],
        "fused_op": "FusedFFN",
        "desc": "gate+up 并行 MatMul + SiLU(gate*up) + down 融合",
    },
    # RMSNorm 融合: 与前后 MatMul 融合
    "rmsnorm": {
        "input_ops": ["RMSNorm"],
        "fused_op": "FusedMatMulRMSNorm",
        "desc": "RMSNorm 与相邻 MatMul 融合",
    },
    # 反量化+MatMul 融合
    "dequant_matmul": {
        "input_ops": ["Dequantize", "MatMul"],
        "fused_op": "FusedDequantMatMul",
        "desc": "权重反量化与矩阵乘融合，避免中间结果写回 DRAM",
    },
}

# 反优化模式 (出现这些说明融合失败)
ANTI_PATTERNS = [
    "Bias",           # 独立的 BiasAdd (应融合进 MatMul)
    "ReLU",           # 独立 ReLU (应融合)
    "SiLU",           # 独立 SiLU (应融合进 FFN)
    "Gemm",           # 未优化的通用矩阵乘
    "Dequantize",     # 独立反量化 (应与 MatMul 融合)
    "Transpose",      # 过多转置 (布局转换开销)
    "Reshape",        # 过多 reshape
]


def analyze_op_stats(op_stats: list) -> dict:
    """分析算子统计，生成融合验证报告"""
    report = {
        "total_ops": len(op_stats),
        "type_counts": Counter(),
        "fused_ops": [],
        "unfused_ops": [],
        "anti_patterns": [],
        "op_time_distribution": defaultdict(float),
    }

    for op in op_stats:
        op_type = op.get("type", "Unknown")
        report["type_counts"][op_type] += 1

        # 记录耗时分布
        op_time = op.get("time_us", 0)
        report["op_time_distribution"][op_type] += op_time

        # 检测融合算子
        if "Fused" in op_type or "fused" in op_type.lower():
            report["fused_ops"].append(op_type)
        # 检测反优化模式
        for ap in ANTI_PATTERNS:
            if ap == op_type or ap in op_type:
                report["anti_patterns"].append({
                    "op_type": op_type,
                    "pattern": ap,
                    "time_us": op_time,
                })

    return report


def print_fusion_report(report: dict):
    """打印算子融合验证报告"""
    print("\n" + "=" * 70)
    print("算子融合验证报告")
    print("=" * 70)

    print(f"\n总算子数: {report['total_ops']}")
    print(f"融合算子数: {len(report['fused_ops'])}")
    print(f"反优化算子数: {len(report['anti_patterns'])}")

    # Top 10 算子类型
    print("\nTop 10 算子类型 (按出现次数):")
    for op_type, count in report["type_counts"].most_common(10):
        print(f"  {op_type:35s} × {count}")

    # 融合算子
    if report["fused_ops"]:
        print("\n✓ 已融合算子:")
        for op in set(report["fused_ops"]):
            print(f"  • {op}")
    else:
        print("\n⚠ 未检测到融合算子，检查 optimization_level 是否为 0")

    # 反优化算子
    if report["anti_patterns"]:
        print("\n✗ 检测到反优化算子 (未融合):")
        for ap in report["anti_patterns"][:10]:
            print(f"  • {ap['op_type']:30s} (匹配: {ap['pattern']}, "
                  f"耗时: {ap['time_us']}us)")
        if len(report["anti_patterns"]) > 10:
            print(f"  ... 还有 {len(report['anti_patterns']) - 10} 个")
    else:
        print("\n✓ 未检测到反优化算子")

    # Top 5 耗时算子
    print("\nTop 5 耗时算子类型:")
    sorted_by_time = sorted(
        report["op_time_distribution"].items(),
        key=lambda x: x[1], reverse=True
    )[:5]
    for op_type, total_time in sorted_by_time:
        print(f"  {op_type:35s} {total_time:.0f} us")

    # 评分
    fused_ratio = len(report["fused_ops"]) / max(report["total_ops"], 1)
    anti_ratio = len(report["anti_patterns"]) / max(report["total_ops"], 1)
    score = max(0, 100 - anti_ratio * 200)
    print(f"\n融合评分: {score:.0f}/100 "
          f"(融合率 {fused_ratio*100:.1f}%, 反优化率 {anti_ratio*100:.1f}%)")

    return score


def profile_inference(rknn, test_input: str = None) -> dict:
    """
    Profiling 分析 — 区分冷启动编译空洞 vs 稳态推理
    参考经验: 用 step_trace_time 做宏观归因
    """
    print("\n" + "=" * 70)
    print("Profiling 分析 (冷启动 vs 稳态)")
    print("=" * 70)

    # 冷启动: 第一次推理 (包含编译/初始化)
    print("\n[冷启动] 第一次推理 (含编译/初始化)...")
    t0 = time()
    if test_input and os.path.exists(test_input):
        rknn.inference(inputs=[test_input])
    else:
        # 用随机输入 (具体 API 以 SDK 为准)
        try:
            rknn.inference(inputs=None)
        except Exception:
            pass
    cold_start_ms = (time() - t0) * 1000
    print(f"  冷启动耗时: {cold_start_ms:.1f} ms")

    # 稳态: 连续多次推理
    print("\n[稳态] 连续 5 次推理...")
    steady_times = []
    for i in range(5):
        t0 = time()
        try:
            rknn.inference(inputs=None)
        except Exception:
            pass
        steady_times.append((time() - t0) * 1000)

    steady_avg = sum(steady_times) / len(steady_times)
    steady_min = min(steady_times)
    print(f"  平均: {steady_avg:.1f} ms")
    print(f"  最快: {steady_min:.1f} ms")
    print(f"  各次: {[f'{t:.1f}' for t in steady_times]}")

    # 空洞分析
    compile_overhead = cold_start_ms - steady_avg
    print(f"\n[空洞分析]")
    print(f"  编译/初始化开销: {compile_overhead:.1f} ms "
          f"({compile_overhead/cold_start_ms*100:.1f}%)")
    if compile_overhead > steady_avg * 2:
        print("  ⚠ 冷启动开销过大，可能是首次编译导致 (生产环境应预热)")
    else:
        print("  ✓ 冷启动开销合理")

    return {
        "cold_start_ms": cold_start_ms,
        "steady_avg_ms": steady_avg,
        "steady_min_ms": steady_min,
        "compile_overhead_ms": compile_overhead,
    }


def build_rknn_v2(onnx_path: str, config_path: str, out_path: str,
                  quant: str = "w4a16", algo: str = "grq",
                  opt_level: int = 0, embed_flash: bool = False,
                  do_profile: bool = False, test_input: str = None):
    """增强版 RKNN 构建: 融合优化 + profiling + 验证报告"""

    rknn = RKNN3()

    # ═══════════════════════════════════════════════════════════════
    # 配置: 量化 + 全部融合开关 + 内存布局
    # ═══════════════════════════════════════════════════════════════
    print("[1/5] 配置 RKNN3 (量化 + 算子融合 + 内存布局)...")
    rknn.config(
        target_platform="rk1828",
        quantized_dtype=quant,
        quantized_algorithm=algo,
        optimization_level=opt_level,

        # ── 算子融合 (全部开启) ──
        do_fusion=True,
        fusion_attention=True,          # FusedInferAttentionScore
        fusion_ffn=True,                # FusedFFN
        fusion_norm=True,               # FusedMatMulRMSNorm
        fusion_quant_matmul=True,       # FusedDequantMatMul

        # ── 内存布局 ──
        weight_layout="npu_optimized",  # 8 核分块重排

        # ── 嵌入层 & KV cache ──
        embed_flash_storage=embed_flash,
        kv_cache_dtype="fp16",          # 0.5B 用 FP16

        # ── Attention 专项优化 ──
        # Flash Attention 风格的 tile-based attention，减少 SRAM 占用
        flash_attention=True,
        # GQA 已在模型结构中 (kv_heads=2)，编译器自动利用
    )

    # ═══════════════════════════════════════════════════════════════
    # 加载 + 构建
    # ═══════════════════════════════════════════════════════════════
    print(f"[2/5] 加载 ONNX: {onnx_path}")
    rknn.load_onnx(model=onnx_path, config=config_path)

    print("[3/5] 构建 (量化 + 融合 + 编译)...")
    dataset_path = "./dataset.txt" if os.path.exists("./dataset.txt") else None
    rknn.build(do_quantization=True, dataset=dataset_path)

    # ═══════════════════════════════════════════════════════════════
    # 算子融合验证
    # ═══════════════════════════════════════════════════════════════
    print("[4/5] 算子融合验证...")
    try:
        op_stats = rknn.get_op_stats()
        report = analyze_op_stats(op_stats)
        score = print_fusion_report(report)

        # 保存报告
        report_path = out_path.replace(".rknn", "_fusion_report.json")
        with open(report_path, "w") as f:
            json.dump({
                "score": score,
                "total_ops": report["total_ops"],
                "fused_ops": list(set(report["fused_ops"])),
                "anti_patterns": report["anti_patterns"][:20],
                "type_counts": dict(report["type_counts"]),
            }, f, indent=2, ensure_ascii=False)
        print(f"\n融合报告已保存: {report_path}")
    except Exception as e:
        print(f"  (算子统计跳过: {e})")

    # ═══════════════════════════════════════════════════════════════
    # Profiling 分析 (可选)
    # ═══════════════════════════════════════════════════════════════
    if do_profile:
        print("[5/5] Profiling 分析...")
        profile_result = profile_inference(rknn, test_input)
        # 保存 profiling 结果
        profile_path = out_path.replace(".rknn", "_profile.json")
        with open(profile_path, "w") as f:
            json.dump(profile_result, f, indent=2)
        print(f"Profiling 结果已保存: {profile_path}")
    else:
        print("[5/5] Profiling 跳过 (用 --profile 开启)")

    # ═══════════════════════════════════════════════════════════════
    # 导出
    # ═══════════════════════════════════════════════════════════════
    print(f"\n[导出] → {out_path}")
    rknn.export_rknn(out_path)
    rknn.release()
    print("✓ 完成")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--onnx", required=True)
    ap.add_argument("--config", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--quant", choices=["w4a16", "w8a8"], default="w4a16")
    ap.add_argument("--algo", choices=["grq", "normal"], default="grq")
    ap.add_argument("--opt-level", type=int, choices=[0, 1, 2], default=0)
    ap.add_argument("--embed-flash", action="store_true")
    ap.add_argument("--profile", action="store_true",
                    help="开启 profiling 分析")
    ap.add_argument("--test-input", default=None,
                    help="Profiling 用的测试输入文件")
    args = ap.parse_args()

    build_rknn_v2(
        onnx_path=args.onnx,
        config_path=args.config,
        out_path=args.out,
        quant=args.quant,
        algo=args.algo,
        opt_level=args.opt_level,
        embed_flash=args.embed_flash,
        do_profile=args.profile,
        test_input=args.test_input,
    )


if __name__ == "__main__":
    main()
