#!/bin/bash
# ============================================================================
# 板上 LLM 诊断 A/B（优化路线 Phase 1：hybrid vs dense 定位实验）
#
# 目的：验证"Qwen3.5 混合架构（recurrent/SSM 层）掉出 IME 加速路径是
# 1.88 tok/s 的元凶"这一假设。对比同板上：
#   - Qwen3.5-0.8B-Q4_0（现状主力，hybrid）
#   - Qwen3.5-2B-Q4_0（hybrid 大档）
#   - Qwen3-1.7B-Q4_0（dense，需下载，约 1GB）
#   - Qwen3-0.6B-Q8_0（既有，未来投机解码 drafter 基线）
#
# 用法（板上，部署目录含 llama-bench + lib*.so，模型在 /root/models）：
#   bash bench_llm_board.sh [/root/models]
#
# 输出：bench_<时间戳>.csv（llama-bench 原生 CSV，可直接回传开发机分析）
# 参数镜像线上配置：KV Q8_0 + FlashAttention（与 voice_bot 一致）
# ============================================================================
set -u

MODELS_DIR="${1:-/root/models}"
BIN_DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="$BIN_DIR/bench_$(date +%Y%m%d_%H%M%S).csv"

export LD_LIBRARY_PATH="$BIN_DIR:${LD_LIBRARY_PATH:-}"

if [ ! -x "$BIN_DIR/llama-bench" ]; then
    echo "错误: $BIN_DIR/llama-bench 不存在（先用 scripts/deploy_bench.sh 部署）" >&2
    exit 1
fi

# ---- 模型清单：路径 | 下载 URL（可空）----
# Qwen3-1.7B 为 dense 架构对照组；HF 直连不通时走 hf-mirror
HF_BASE="${HF_ENDPOINT:-https://hf-mirror.com}"
MODELS=(
    "Qwen3.5-0.8B-Q4_0.gguf|"
    "Qwen3.5-2B-Q4_0.gguf|"
    "Qwen3-1.7B-Q4_0.gguf|${HF_BASE}/unsloth/Qwen3-1.7B-GGUF/resolve/main/Qwen3-1.7B-Q4_0.gguf"
    "Qwen3-0.6B-Q8_0.gguf|"
)

echo "model,threads,pp512,tg128" > "$OUT"

for entry in "${MODELS[@]}"; do
    name="${entry%%|*}"
    url="${entry#*|}"
    path="$MODELS_DIR/$name"

    if [ ! -f "$path" ]; then
        if [ -n "$url" ]; then
            echo "==> 下载 $name (来自 $url)..."
            curl -L -C - --retry 3 -o "$path" "$url" || { echo "下载失败，跳过 $name"; continue; }
        else
            echo "==> 缺少 $path，跳过"
            continue
        fi
    fi

    echo "==> Benchmark: $name"
    "$BIN_DIR/llama-bench" \
        -m "$path" \
        -t 4,8 \
        -p 512 \
        -n 128 \
        -fa 1 \
        -ctk q8_0 -ctv q8_0 \
        -o csv 2>/dev/null | tail -n +2 >> "$OUT"
done

echo ""
echo "==================== 汇总 ===================="
column -t -s',' "$OUT" 2>/dev/null || cat "$OUT"
echo ""
echo "完成: $OUT（回传开发机: scp 板:$OUT .）"
