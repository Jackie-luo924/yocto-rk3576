# GUIDE05-RK3576-RK1828部署Qwen3-8B大模型指南

> 目标：在 RK3576 主机上挂载 RK1828（RK182X）M.2 AI 算力卡，离线部署并运行 **Qwen3-8B** 大模型。
> ✅ 宿主系统：RKNN3 SDK V1.0.0 官方支持 **Android 与 Linux 双系统**（RK3588/RK3576 + RK1820/RK1828 组合），
> 本项目 RK3576 的 **Android 14 亦可直接部署**（详见 §1、§3、§10 Q1）。

| 项目 | 内容 |
|------|------|
| 文档版本 | v1.0 |
| 日期 | 2026-11-16 |
| 状态 | ⚠️ 指南（含待确认项，执行前需以厂商资料为准） |
| 目标硬件 | RK3576（IDO-EVB7608-V1）+ RK1828 M.2 算力卡（5GB / 20 TOPS） |
| 目标模型 | Qwen3-8B（INT4 / W4A16） |
| 软件栈 | RKNN3 SDK V1.0.0 + RKLLM-Toolkit（转换）+ RKLLM/RKNN3 Runtime（板端） |
| 上级文档 | [README](../README.md) |
| 关联文档 | [DOC-RK3576-Android软件架构](../rk3576/DOC-RK3576-Android软件架构.md)、[GUIDE01-Yocto环境](../rk3576/GUIDE01-RK3576-Yocto开发环境搭建指南.md) |
| 图表语言 | PlantUML |

---

## 0. 目的与范围

本文回答：**如何在 RK3576 上把 Qwen3-8B 跑起来**，覆盖硬件识别 → 宿主系统准备 → 驱动安装验证 →
模型转换 → 板端运行时部署 → 运行与性能预期 → 内存预算 → 排障。

不在范围：模型微调、多卡级联（RK1828 多卡可扩至 27B，需 OEM 定制）、RKLLM 量化算法原理。

---

## 1. 硬件识别与先决条件

### 1.1 你买到的是什么（来自图片与官方规格）

| 项 | 值 |
|----|----|
| 产品名 | RK182X M.2 算力卡（Rockchip RK1820/RK1828 系列） |
| 你这款（5GB） | **RK1828**（RK1820 为 2.5GB、支持 3B；RK1828 为 5GB、支持 7B/8B） |
| 算力 | **20 TOPS @ INT8** |
| 精度 | INT4 / INT8 / INT16 / FP8 / FP16 / BF16 |
| 片上内存 | **5 GB 3D 堆叠 DRAM，1 TB/s 带宽** |
| 处理器 | 3× 64-bit RISC-V 核（协处理器本体） |
| 宿主接口 | **M.2 B-M Key，PCIe 2.1 ×1 Lane** |
| 供电 | **需 12V（VCC_IN），M.2 槽本身 3.3V 不够** |
| 功耗 | 平均 13.6 W / 峰值 29.4 W（7B 负载） |
| 尺寸 | 25 × 81 × 21.75 mm（含散热片，带风扇） |

### 1.2 三个"卡脖子"先决条件（务必先确认）

1. **宿主 OS 支持 Android/Linux 双系统**：RKNN3 SDK V1.0.0 官方适配 RK3588/RK3576 + RK1820/RK1828
   组合，Android 14 与 Linux（Debian 12 / Rockchip BSP / Yocto）均为官方支持宿主（见 §10 Q1）。
2. **12V 独立供电**：M.2 槽仅提供 3.3V，RK1828 峰值 29.4W 的 12V 需外接（卡上有独立 12V 输入口）。
3. **M.2 槽形态（已确认）**：EVB7608-V1 的 J7 为标准 M.2 **M-key** 座、**PCIe 2.1**、2280；RK1828 为 B+M-key 卡可插 M-key 座，但需核对 PCIe x1 走线匹配。

---

## 2. 部署架构

```plantuml
@startuml RK3576-RK1828-Qwen3-8B部署架构
skinparam componentStyle rectangle
skinparam backgroundColor #FFFFFF

package "x86 Linux PC（模型转换机，一次性）" {
    [HuggingFace\nQwen3-8B-Instruct] as HF
    [RKLLM-Toolkit\n（rknn3-toolkit / rknn-llm）\n量化 + 转换] as CONV
    [Qwen3-8B.rkllm\n（INT4/W4A16）] as MODEL
    HF --> CONV : 原始权重
    CONV --> MODEL
}

package "RK3576（Android/Linux 宿主）" {
    [RKNN3 驱动\n（PCIe 枚举 RK1828）] as DRV
    [RKLLM Runtime\nlibrkllmrt.so / rknn3_session_test] as RT
    [应用层\nllm_demo / rkllm3_server\nWeb Chat :5000] as APP
    APP --> RT
    RT --> DRV
    MODEL ..> RT : 下发 .rkllm
}

package "RK1828 M.2 算力卡（协处理器）" {
    [5GB DRAM（1TB/s）] as DRAM
    [NPU 20 TOPS\nINT4/INT8/FP16...] as NPU
    [3× RISC-V 核] as RISCV
}

DRV --> NPU : PCIe 2.1 ×1
NPU --> DRAM
RISCV --> DRAM

@enduml
```

**核心认知**：RK1828 是一颗**独立协处理器**（自带 RISC-V 核 + 5GB 内存 + NPU），不是 RK3576 内置 NPU
（那只有 6 TOPS）。RK3576 只负责"喂数据/收 token"，模型权重与计算全部落在 RK1828 卡上，走 PCIe 2.1 ×1。

---

## 3. 环境准备（宿主 Android / Linux）

> RKNN3 SDK V1.0.0 同时支持 Android 与 Linux 宿主：
> - **Android 14**：本项目主线；内核需使能 PCIe 与 RK1828 设备树节点，runtime 用 SDK 提供的 Android 版 `.so`。
> - **Linux/Yocto**：已有环境（[GUIDE01](../rk3576/GUIDE01-RK3576-Yocto开发环境搭建指南.md)）；Debian 12 参考 DFRobot/Firefly 镜像。
> 二者 PCIe 枚举与驱动逻辑等价，仅用户态 runtime 与部署方式不同（`dpkg`/`systemd` vs `adb push`/`init.rc`）。

1. 确认内核已使能 PCIe 与 RK1828 相关节点（设备树 `rk1828` / `pcie` 节点）。
2. 插入 M.2 卡 → 接 12V → 上电。
3. 确认 PCIe 枚举到设备：

```bash
lspci | grep -i 1828
# 期望出现 RK1828 相关的 PCIe 设备（vendor 0x1d87 Rockchip 系列）
```

---

## 4. 驱动安装与验证

> 驱动/运行时以官方仓库 `github.com/airockchip/rknn3-toolkit` 与厂商（易百纳/DFRobot）SDK 为准。
> **Android 宿主**：内核驱动随 Android BSP 编译进内核（或作为 vendor 模块），runtime 的 Android 版 `.so`
> 通过 `adb push` 推入 `/vendor/lib64/`，服务以 `init.rc` 拉起，SELinux 需放行 NPU/PCIe 设备访问；无 `dpkg`/`sudo`。

1. 安装 RKNN3 驱动（板端）：

```bash
# 以厂商 SDK 内的驱动安装脚本为准（示意）
sudo dpkg -i rknn3-driver/*.deb        # 或 ./install.sh
sudo reboot
```

2. 验证设备健康与 PCIe 连接：

```bash
rknn-smi info
# 期望输出：设备在位、NPU 20 TOPS、DRAM 5GB、PCIe 连接正常、驱动/固件版本号
```

3. 冒烟测试（用最小模型验证链路，先别上 8B）：

```bash
# 下载官方预转换 Qwen3-0.6B 的 .rkllm，运行 session 测试
rknn3_session_test ./Qwen3-0.6B.rkllm
# 有正常 token 输出即代表 驱动→PCIe→NPU→DRAM 全链路打通
```

> 先跑通 0.6B/3B，再上 8B，能极大缩小排障面（区分"驱动/硬件问题" vs "内存/模型问题"）。

---

## 5. 模型转换（RKLLM-Toolkit，Qwen3-8B → .rkllm）

在 x86 Linux PC 上做一次性转换（需较大内存，建议 ≥ 32GB RAM + 100GB 磁盘）：

```bash
# 1) 拉取模型
git lfs install
git clone https://huggingface.co/Qwen/Qwen3-8B-Instruct

# 2) 安装 RKLLM-Toolkit（conda 环境）
conda create -n rkllm python=3.10 -y && conda activate rkllm
pip install rkllm-toolkit   # 或从 airockchip/rknn-llm 源码安装

# 3) 转换（目标平台以 SDK 支持列表为准，RK1828 可能为 "rk1828" / "rk182x"）
python convert.py \
  ./Qwen3-8B-Instruct \
  <target_platform> \
  w4a16 \
  ./Qwen3-8B-Instruct.rkllm
```

| 参数 | 说明 |
|------|------|
| `target_platform` | NPU 平台标识，**以 RKLLM-Toolkit 文档为准**（RK1828 需查支持列表，勿写死 `rk3576`） |
| 量化 dtype | LLM/VLM 官方策略为 **W4A16 G32**（INT4 权重 + FP16 激活）；8B 在 5GB 卡上**必须 W4A16**，W8A8（~8.5GB）会超内存 |
| 校准数据集 | RKLLM 提供默认校准集；W4A16 多为免校准/轻校准路径 |

> ⚠️ `target_platform`、量化参数、校准集是**最易踩坑**处，务必对照 RKLLM-Toolkit 的
> `supported_models` 与 `target_platform` 列表；本节命令为流程示意，非可直接复制的最终命令。

---

## 6. 板端运行时部署

1. 拷贝产物到板端：

```bash
# 板端
adb push ./Qwen3-8B-Instruct.rkllm /userdata/models/     # Linux 下用 scp/rsync
```

2. 运行（两种方式任选）：

```bash
# 方式 A：命令行 llm_demo（交互式对话）
./llm_demo ./Qwen3-8B-Instruct.rkllm <max_new_tokens> <max_context_len> <top_k> <top_p> <temperature> <repeat_penalty>

# 方式 B：Web 对话（rkllm3_server / Docker 方案，DFRobot 示例）
# 模型文件放 /userdata/models，run.sh 起 Docker，浏览器访问 http://<board-ip>:5000
```

3. 确认 token 正常输出、显存（DRAM）占用合理：

```bash
rknn-smi -m   # 查看 5GB DRAM 占用与 NPU 负载（命令名以 SDK 为准）
```

---

## 7. 运行与性能预期

官方基准（128 input / 128 new tokens，来自产品页，供预期参考）：

| 模型 | 加速芯片 | TTFT | TPOT | Decode TPS |
|------|---------|------|------|-----------|
| Qwen3-8B | RK1828 | ~175.6 ms | ~19.7 ms | ~62 TPS |
| Qwen3-4B | RK1828 | ~109.8 ms | ~11.3 ms | ~88 TPS |
| Qwen2.5-0.5B | RK182X | ~21.7 ms | ~4.5 ms | ~224 TPS |

> 解读：8B 在 5GB 卡上约 **62 token/s 解码、首 token 约 0.18s**，适合端侧对话/摘要，非高并发服务。
> 短上下文基准与长 prompt 实际表现有差异；上下文越长，KV cache 越大、可用内存越紧。

---

## 8. 内存预算（5GB 卡的物理边界）

| 项目 | 估算占用 | 说明 |
|------|---------|------|
| Qwen3-8B INT4 权重 | ~4.3–4.5 GB | 8B × 0.5B/参数（嵌入/输出层常留 FP16） |
| 运行时 + 激活 | ~0.2–0.3 GB | RKLLM 运行时、临时缓冲 |
| **剩余给 KV cache** | **~0.3–0.5 GB** | 决定最大上下文长度 |

**结论**：

1. 8B 在 5GB 卡上**能跑，但上下文受限**：建议 `max_context_len ≤ 2k`，KV cache 用 INT8 甚至 INT4 量化。
2. 若需要更长上下文或更高精度（W8A8），8B 权重 ~8.5GB 会**超内存**，必须用 W4A16 或降级 4B 模型。
3. 优先用厂商预转换的 **Qwen3-8B-W4A16** 模型（官方 model-zoo 通常已给好），避免自己量化引入 OOM。

---

## 9. 排障速查

| 症状 | 可能原因 | 处置 |
|------|---------|------|
| `lspci` 看不到设备 | 12V 未接 / PCIe 未使能 / M.2 槽非 PCIe | 查供电与设备树 PCIe 节点 |
| `rknn-smi` 报错 | 驱动未装/版本不符 | 重装 RKNN3 驱动，核对内核版本 |
| 加载 8B 模型 OOM | 权重 + KV 超 5GB | 换 W4A16，压 `max_context_len`，KV 量化 |
| 转换报"不支持 target" | `target_platform` 写错 | 查 RKLLM-Toolkit 支持列表 |
| 有输出但乱码/质量差 | 量化/校准不足 | 用官方预转换模型，勿自量化 |

---

## 10. 待确认与风险

| 编号 | 事项 | 影响 | 建议 |
|------|------|------|------|
| Q1 | Android 宿主的 runtime 版本/接口与部署细节 | Android 侧落地步骤 | RKNN3 SDK V1.0.0 已支持 Android；核对 SDK 内 Android 版 `.so`、示例与 SELinux 配置 |
| Q2 | M-key 槽 PCIe 走线是否与 RK1828 卡（PCIe 2.1 x1）匹配 | 能否点亮卡 | 已确认 J7 为 M.2 M-key/PCIe2.1/2280；12V 外接；还需核对原理图 PCIe 走线 |
| Q3 | RKLLM-Toolkit 对 RK1828 的 `target_platform` 值 | 转换命令 | 查官方 `supported_models` / model-zoo |
| Q4 | 厂商是否提供 Qwen3-8B 预转换 `.rkllm` | 省去自量化 | 优先用易百纳/DFRobot 预转换模型 |
| R1 | 8B 上下文过短（~2k） | 长文本能力受限 | 接受或降级 4B / 多卡级联 |

---

## 11. 参考 / Sources

- 官方 SDK：https://github.com/airockchip/rknn3-toolkit
- RKLLM（模型转换/运行时）：https://github.com/airockchip/rknn-llm
- Model Zoo：https://gitee.com/livingbody/rknn3-model-zoo
- 瑞芯微 RKNN3 SDK V1.0.0 发布：http://www.rock-chips.com/a/cn/news/rockchip/2026/0309/2163.html
- RKNN3 SDK V1.0.0 详情（明确 Android/Linux 双系统支持）：https://rockchips.net/rknn3-sdk-v-1-0-0-released/
- RK182X M.2 Module Datasheet：https://rockchip.fr/RK182X%20M.2%20Module%20datasheet%20V1.0.pdf
- RK1820/RK1828 Datasheet：https://rockchip.fr/RK182X%20datasheet%20V1.4.pdf
- DFRobot RK1828 M.2 模块（含 Getting Started）：https://wiki.dfrobot.com/dfr1263/
- Firefly RK182X LLM 用法：https://community.t-firefly.com/en/docs/products/development-kits/RK182X-Development-Kit/usage-llm-rockchip
