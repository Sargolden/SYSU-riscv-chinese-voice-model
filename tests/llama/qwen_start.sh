
LLAMA_BIN="/home/sargolden/SYSU-riscv-chinese-voice-model/third_party/llama.cpp/build/bin/llama-cli"
MODEL_PATH="/home/sargolden/SYSU-riscv-chinese-voice-model/models/Qwen3-4B-Q8_0.gguf"


THREADS=$(nproc)

echo "正在启动..."
echo "使用模型: $MODEL_PATH"

# 执行命令
# -cnv: 开启对话模式 (自动适配 User/Assistant)
# -c 4096: 上下文长度 (根据内存情况调整)
# --temp 0.6: 温度系数，控制回答的随机性
# "$@" : 允许你在运行脚本时传入额外的参数 (比如 -p "提示词")

$LLAMA_BIN \
    -m "$MODEL_PATH" \
    --color on\
    -cnv \
    -t $THREADS \
    -c 4096 \
    --temp 0.6 \
    --top-k 20 \
    --top-p 0.95 \
    "$@"