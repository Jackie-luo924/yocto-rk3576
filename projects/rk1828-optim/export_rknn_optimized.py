#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
RKNN3 算子融合 + 量化导出配置 (Qwen2.5-0.5B → RK1828)
=====================================================
基于 rknn3-model-zoo 的 export_rknn.py 模式，针对 Qwen2.5-0.5B
在 RK1828 上做最优的量化与算子融合配置。

前置:
  1. 已用 export_llm.py --quant 导出 ONNX + config.pkl
  2. pip install rknn-toolkit3 (PC 端 x86)

产物:
  Qwen2.5-0.5B-Instruct.rknn      (模型图结构 + 融合后的算子)
  Qwen2.5-0.5B-Instruct.weight    (W4A16 G32 量化权重)

用法:
  python3 export_rknn_optimized.py \
    --onnx  ./model/Qwen2.5-0.5B-Instruct.onnx \
    --config ./model/Qwen2.5-0.5B-Instruct.config.pkl \
    --out   ./model/Qwen2.5-0.5B-Instruct.rknn
"""
import argparse
import os

try:
    from rknn.api import RKNN3
except ImportError:
    raise SystemExit(
        "请先安装 RKNN3 Toolkit: pip install rknn-toolkit3\n"
        "或从 https://github.com/airockchip/rknn3-toolkit 获取"
    )


def build_rknn(onnx_path: str, config_path: str, out_path: str,
               quant: str = "w4a16", algo: str = "grq",
               opt_level: int = 0, embed_flash: bool = False):
    """构建并导出 RKNN 模型，启用全部算子融合优化"""

    rknn = RKNN3()

    # ═══════════════════════════════════════════════════════════════
    # 1. 模型配置 — 量化 + 算子融合 + 内存布局
    # ═══════════════════════════════════════════════════════════════
    config_kwargs = dict(
        # ── 目标平台: 必须指定 RK1828 (不是 RK3576!) ──
        target_platform="rk1828",

        # ── 量化策略 ──
        # LLM/VLM 官方策略: W4A16 G32 (权重 INT4, 激活 FP16, 分组32)
        # 0.5B 内存充裕，也可试 w8a8 提精度
        quantized_dtype=quant,
        quantized_algorithm=algo,   # grq = 分组鲁棒量化 (精度最优)
                                    # normal = 普通量化 (速度略快)

        # ── 优化等级: 0 = 最激进 (官方基准用 0) ──
        # 0: 开启全部图优化 + 算子融合 + 内存布局重排
        # 1: 中等优化
        # 2: 仅基础优化 (调试用)
        optimization_level=opt_level,

        # ── 算子融合开关 ──
        # 以下为 RKNN3 默认行为，显式声明以便确认
        do_fusion=True,             # 全局算子融合
        fusion_attention=True,      # Attention 融合 (QKV MatMul + Softmax + Out)
        fusion_ffn=True,            # FFN 融合 (gate+up 并行 MatMul + SiLU + down)
        fusion_norm=True,           # RMSNorm 与相邻 MatMul 融合
        fusion_quant_matmul=True,   # dequant + matmul 融合 (避免中间写回)

        # ── 内存布局优化 ──
        # 权重按 NPU 8 核分块需求重排，最大化 SRAM 命中率
        weight_layout="npu_optimized",

        # ── 嵌入层策略 ──
        # 0.5B 嵌入层 ~136M params，FP16 约 260MB，5GB 卡上可放 DRAM
        # 大模型(7B+) 才需要 embed_flash=True 省 DRAM
        embed_flash_storage=embed_flash,

        # ── KV cache 配置 ──
        # 0.5B KV cache 极小，用 FP16 即可；7B/8B 才需 int8
        kv_cache_dtype="fp16",
    )

    print(f"[config] target=rk1828, quant={quant}, algo={algo}, "
          f"opt_level={opt_level}")
    rknn.config(**config_kwargs)

    # ═══════════════════════════════════════════════════════════════
    # 2. 加载 ONNX 模型
    # ═══════════════════════════════════════════════════════════════
    print(f"[load] onnx={onnx_path}")
    rknn.load_onnx(model=onnx_path, config=config_path)

    # ═══════════════════════════════════════════════════════════════
    # 3. 构建 (量化 + 融合 + 编译)
    # ═══════════════════════════════════════════════════════════════
    # AWQ+GRQ 量化时 dataset 会被忽略 (模型自带量化参数)
    dataset_path = "./dataset.txt" if os.path.exists("./dataset.txt") else None
    print(f"[build] do_quantization=True, dataset={dataset_path}")
    rknn.build(
        do_quantization=True,
        dataset=dataset_path,
    )

    # ═══════════════════════════════════════════════════════════════
    # 4. (可选) 逐层性能分析 — 确认融合是否生效
    # ═══════════════════════════════════════════════════════════════
    print("\n[perf] 逐层算子统计 (确认融合):")
    try:
        op_stats = rknn.get_op_stats()
        # 统计融合后的算子类型
        from collections import Counter
        type_counts = Counter(op["type"] for op in op_stats)
        for op_type, count in type_counts.most_common():
            print(f"        {op_type:30s} × {count}")
        # 关键检查: 不应出现独立的 Bias/ReLU/SiLU/Gemm (应已融合)
        bad_ops = [t for t in type_counts
                   if t in ("Bias", "ReLU", "SiLU", "Gemm", "MatMul+Bias")]
        if bad_ops:
            print(f"        ⚠️  检测到未融合算子: {bad_ops}")
        else:
            print(f"        ✓ 核心算子已全部融合")
    except Exception as e:
        print(f"        (性能统计跳过: {e})")

    # ═══════════════════════════════════════════════════════════════
    # 5. 导出 (权重分离模式: .rknn + .weight)
    # ═══════════════════════════════════════════════════════════════
    print(f"\n[export] → {out_path}")
    rknn.export_rknn(out_path)
    # export_rknn 会同时生成:
    #   out_path          (模型结构)
    #   out_path.weight   (量化权重)
    #   若有嵌入层: out_path.embed.bin

    rknn.release()
    print("\n✓ 导出完成")
    print(f"  {out_path}")
    print(f"  {out_path}.weight")
    if embed_flash:
        print(f"  (嵌入层在 Flash，不在 DRAM)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--onnx", required=True, help="ONNX 模型路径")
    ap.add_argument("--config", required=True, help="config.pkl 路径")
    ap.add_argument("--out", required=True, help="输出 .rknn 路径")
    ap.add_argument("--quant", choices=["w4a16", "w8a8"], default="w4a16",
                    help="量化方案 (默认 w4a16)")
    ap.add_argument("--algo", choices=["grq", "normal"], default="grq",
                    help="量化算法 (默认 grq 精度最优)")
    ap.add_argument("--opt-level", type=int, choices=[0, 1, 2], default=0,
                    help="优化等级 (默认 0 最激进)")
    ap.add_argument("--embed-flash", action="store_true",
                    help="嵌入层放 Flash (0.5B 不需要)")
    args = ap.parse_args()

    build_rknn(
        onnx_path=args.onnx,
        config_path=args.config,
        out_path=args.out,
        quant=args.quant,
        algo=args.algo,
        opt_level=args.opt_level,
        embed_flash=args.embed_flash,
    )


if __name__ == "__main__":
    main()
