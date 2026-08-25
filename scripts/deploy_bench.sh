#!/bin/bash
# ============================================================================
# 部署 llama-bench 诊断工具包到 MilkV Jupiter 板（开发机侧执行）
#
# 产物来源：/tmp/opencode/bench-riscv/build/bin（与主构建完全同源：
# 同 toolchain、同 RVV/IME1 标志、同 xsmtvdotii march，已验证 160 条 vmadot）
#
# 用法（开发机）：
#   bash scripts/deploy_bench.sh [user@board-ip] [板上目录]
# 默认: root@100.87.167.22 /root/llama-bench
#
# 部署后板上执行：
#   cd /root/llama-bench && bash bench_llm_board.sh /root/models
# ============================================================================
set -e

BOARD="${1:-root@100.87.167.22}"
REMOTE_DIR="${2:-/root/llama-bench}"
SRC="/tmp/opencode/bench-riscv/build/bin"

if [ ! -x "$SRC/llama-bench" ]; then
    echo "错误: $SRC/llama-bench 不存在。先在 /tmp/opencode/bench-riscv 完成 llama-bench 交叉构建。" >&2
    exit 1
fi

TMP=$(mktemp -d)
cp "$SRC"/llama-bench "$SRC"/lib*.so* "$TMP/"
cp "$(dirname "$0")/bench_llm_board.sh" "$TMP/"

echo "==> 上传到 $BOARD:$REMOTE_DIR ..."
ssh "$BOARD" "mkdir -p $REMOTE_DIR"
scp "$TMP"/* "$BOARD:$REMOTE_DIR/"
rm -rf "$TMP"

echo "==> 完成。板上执行: ssh $BOARD 'cd $REMOTE_DIR && bash bench_llm_board.sh /root/models'"
