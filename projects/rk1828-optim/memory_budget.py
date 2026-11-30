#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Qwen2.5-0.5B 在 RK1828 (5GB DRAM) 上的内存预算计算器
=====================================================
精确计算 W4A16 / W8A8 量化下，不同上下文长度的内存占用，
帮助判断 5GB 卡的余量与优化空间。

模型: Qwen2.5-0.5B-Instruct
  hidden_size         = 896
  num_hidden_layers   = 24
  num_attention_heads = 14
  num_key_value_heads = 2      (GQA)
  head_dim            = 64
  intermediate_size   = 4864   (SwiGLU: gate + up, 各 4864)
  vocab_size          = 151936
  total_params        ≈ 494M

用法:
  python3 memory_budget.py
  python3 memory_budget.py --ctx 8192 --quant w4a16
"""
import argparse

# ───────────── 模型架构常量 ─────────────
HIDDEN = 896
LAYERS = 24
Q_HEADS = 14
KV_HEADS = 2          # GQA
HEAD_DIM = 64
INTER = 4864          # FFN intermediate (gate + up 各 4864)
VOCAB = 151936
TOTAL_PARAMS = 494_000_000   # ~0.494B

# ───────────── 量化位宽 (byte/param) ─────────────
# W4A16: 权重 4bit, 激活 FP16
#   权重存储: 4bit = 0.5 byte
#   scale(G32): 每32个权重1个FP16 scale → 2/32 = 0.0625 byte
#   zero-point(G32): 每32个权重1个INT4 zp → 0.5/32 = 0.015625 byte
#   合计 ≈ 0.578 byte/param
W4A16_BYTES_PER_PARAM = 0.578

# W8A8: 权重 8bit, 激活 INT8
#   权重: 1 byte
#   scale(per-channel): 每输出通道1个FP16 → 通常 < 0.01 byte/param
#   合计 ≈ 1.01 byte/param
W8A8_BYTES_PER_PARAM = 1.01

# FP16 基线
FP16_BYTES_PER_PARAM = 2.0

# ───────────── 运行时开销 (固定) ─────────────
RUNTIME_OVERHEAD_MB = 150       # RKNN3 Runtime + NPU 固件 + 缓冲
ACTIVATIONS_MB_DECODE = 80      # Decode 阶段激活 (batch=1)
ACTIVATIONS_MB_PREFILL = 200    # Prefill 阶段激活 (batch=1, 长 prompt)


def kv_cache_mb(ctx_len: int, dtype: str = "fp16") -> float:
    """计算 KV cache 内存占用 (MB)"""
    bytes_per_elem = 2 if dtype == "fp16" else 1  # fp16=2, int8=1
    # KV cache = 2(K+V) × layers × ctx × kv_heads × head_dim × bytes
    bytes_total = 2 * LAYERS * ctx_len * KV_HEADS * HEAD_DIM * bytes_per_elem
    return bytes_total / (1024 * 1024)


def weight_mb(quant: str) -> float:
    """计算模型权重内存占用 (MB)"""
    if quant == "w4a16":
        bpp = W4A16_BYTES_PER_PARAM
    elif quant == "w8a8":
        bpp = W8A8_BYTES_PER_PARAM
    else:
        bpp = FP16_BYTES_PER_PARAM
    return (TOTAL_PARAMS * bpp) / (1024 * 1024)


def embedding_mb(quant: str) -> float:
    """嵌入层 (embed_tokens + lm_head) 内存，通常保留较高精度"""
    embed_params = VOCAB * HIDDEN  # 151936 × 896 ≈ 136M
    # 嵌入层常用 FP16 (即使权重 W4，嵌入层也常留 FP16 以保精度)
    return (embed_params * FP16_BYTES_PER_PARAM) / (1024 * 1024)


def total_memory_mb(ctx_len: int, quant: str, kv_dtype: str = "fp16",
                    embed_flash: bool = False) -> dict:
    """计算总内存预算，返回分项"""
    w = weight_mb(quant)
    emb = 0 if embed_flash else embedding_mb(quant)
    kv = kv_cache_mb(ctx_len, kv_dtype)
    act = ACTIVATIONS_MB_DECODE
    rt = RUNTIME_OVERHEAD_MB
    total = w + emb + kv + act + rt
    return {
        "weights": round(w, 1),
        "embedding": round(emb, 1),
        "kv_cache": round(kv, 1),
        "activations": round(act, 1),
        "runtime": round(rt, 1),
        "total": round(total, 1),
        "free_5gb": round(5120 - total, 1),
    }


def main():
    ap = argparse.ArgumentParser(description="Qwen2.5-0.5B on RK1828 内存预算")
    ap.add_argument("--ctx", type=int, nargs="+",
                    default=[1024, 2048, 4096, 8192, 16384, 32768],
                    help="上下文长度列表")
    ap.add_argument("--quant", choices=["w4a16", "w8a8", "fp16"],
                    default="w4a16", help="量化方案")
    ap.add_argument("--kv-dtype", choices=["fp16", "int8"], default="fp16",
                    help="KV cache 精度")
    ap.add_argument("--embed-flash", action="store_true",
                    help="嵌入层放 Flash (省 DRAM)")
    args = ap.parse_args()

    print("=" * 78)
    print(f"Qwen2.5-0.5B-Instruct 内存预算 (RK1828 5GB DRAM)")
    print(f"量化: {args.quant} | KV cache: {args.kv_dtype} | "
          f"嵌入层Flash: {args.embed_flash}")
    print("=" * 78)

    header = f"{'ctx_len':>10} {'weights':>10} {'embedding':>10} " \
             f"{'kv_cache':>10} {'activ':>8} {'runtime':>10} " \
             f"{'total':>10} {'free@5GB':>10}"
    print(header)
    print("-" * 78)

    for ctx in args.ctx:
        m = total_memory_mb(ctx, args.quant, args.kv_dtype, args.embed_flash)
        print(f"{ctx:>10} {m['weights']:>10.1f} {m['embedding']:>10.1f} "
              f"{m['kv_cache']:>10.1f} {m['activations']:>8.1f} "
              f"{m['runtime']:>10.1f} {m['total']:>10.1f} "
              f"{m['free_5gb']:>10.1f}")

    print("-" * 78)
    print("\n说明:")
    print("  weights    — 模型权重 (不含嵌入层)")
    print("  embedding  — embed_tokens + lm_head (~136M params, FP16)")
    print("  kv_cache   — KV cache, 与 ctx_len 线性相关")
    print("  activ      — Decode 阶段激活 (~80 MB, batch=1)")
    print("  runtime    — RKNN3 Runtime + NPU 固件 (~150 MB)")
    print("  free@5GB   — 5120 MB DRAM 剩余空间")

    # 关键结论
    print("\n" + "=" * 78)
    print("关键结论 (Qwen2.5-0.5B @ RK1828 5GB):")
    print("=" * 78)
    base = total_memory_mb(8192, "w4a16", "fp16", False)
    print(f"  • W4A16 + 8K ctx + KV(FP16): 总占用 {base['total']:.0f} MB, "
          f"剩余 {base['free_5gb']:.0f} MB ({base['free_5gb']/5120*100:.0f}%)")
    print(f"  • 0.5B 在 5GB 卡上内存极充裕，可放心使用长上下文 (32K)")
    print(f"  • 若追求极致精度，可换 W8A8 (权重 +200MB，仍 < 1GB)")
    print(f"  • 若要跑多模型并发，剩余 ~4.4GB 可再放 3-4 个 0.5B 模型")


if __name__ == "__main__":
    main()
