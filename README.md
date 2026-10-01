# 基于 RISC-V 的中文语音交互大模型部署

中山大学集成电路学院 2025-2026 大创项目。

在 MilkV Jupiter M1 (Spacemit X60, 16GB RAM, BianbuOS 2.0) 上部署完整的中文语音助手。

> **English**: A fully offline Chinese voice assistant deployed on RISC-V hardware
> (MilkV Jupiter M1, SpacemiT X60). The pipeline combines VAD-triggered recording,
> offline ASR (SenseVoice), a local LLM (Qwen3, via llama.cpp with RVV/IME
> optimizations), and streaming TTS (VITS via sherpa-onnx). Everything runs
> on-device with no cloud dependency. See [Quick Start](#快速开始) below and
> [docs/architecture.md](docs/architecture.md) (Chinese) for details.

## 流水线

```
VAD 触发 → 录音 → 离线 ASR (SenseVoice) → LLM (Qwen) → 流式 TTS (icefall VITS) → 播放 → 循环
```

## 目录结构

```
├── include/            # 头文件
├── src/                # 源文件
├── boards/             # 板级配置 (<BOARD>.cmake + <BOARD>.ini)
├── config/             # 配置文件模板
├── scripts/            # 构建/基准/监控脚本
├── docs/               # 详细文档
├── patches/            # 对第三方子模块的补丁
├── toolchain-riscv.cmake  # RISC-V 交叉编译工具链文件
├── third_party/        # 子模块 (llama.cpp, whisper.cpp, sherpa-onnx, miniaudio, speexdsp)
└── models/             # 模型文件 (自行下载, 不提交)
```

## 快速开始

### 下载模型

```bash
mkdir models && cd models
# ASR: SenseVoice int8
aria2c -x 4 -s 4 https://hf-mirror.com/csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17/resolve/main/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17.tar.bz2
tar xvf sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17.tar.bz2

# LLM: Qwen3-1.7B Q4_0 (X60 实测定型，质量优先；低端板卡可换 0.8B)
aria2c -x 16 -s 16 https://huggingface.co/Qwen/Qwen3-1.7B-GGUF/resolve/main/Qwen3-1.7B-Q4_0.gguf

# TTS: icefall VITS (zh aishell3)
wget https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/vits-icefall-zh-aishell3.tar.bz2
tar xvf vits-icefall-zh-aishell3.tar.bz2
```

### 编译

```bash
# x86 开发机
./scripts/build_x86.sh

# RISC-V 交叉编译 (默认 SpacemiT X60 /opt/spacemit 工具链)
./scripts/build_riscv.sh

# 其他 RISC-V 板卡 (例如无 RVV/无 SpacemiT 加速的通用板卡)
BOARD=generic_riscv ./scripts/build_riscv.sh
```

可用 `BOARD` 值见 `boards/` 目录；移植新板卡只需新增 `boards/<BOARD>.cmake` + `boards/<BOARD>.ini`。

### 运行

```bash
# VAD 自动模式 (默认)
./build/voice_bot

# 手动键盘模式
./build/voice_bot --manual

# 指定 INI 配置文件（模型路径、线程数等均在 INI 中设置）
./build/voice_bot --config boards/spacemit_x60.ini
```

### 参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `--config <path>` | 指定 INI 配置文件 | `config/default.ini` |
| `--vad` / `--manual` | 运行模式 | `--vad` |

其余配置项（模型路径、线程数、采样率、推理后端、核绑定等）均通过 INI 文件设置，
模板见 `config/default.ini.example`，板级配置见 `boards/<BOARD>.ini`。

## 文档

- [VF2 VAD 诊断修复版：构建、板测与验证限制](docs/03-VF2诊断版使用说明.md)

- [系统架构](docs/architecture.md)
- [交叉编译完整教程](docs/cross-compile-guide.md)
- [IME NORM 补丁详解](docs/ime-norm-patch-analysis.md)
- [变更日志](docs/changelog.md)
- [答辩题库](docs/defense-qa.md)
- [答辩指标采集教程](docs/metrics-collection-guide.md)
- [贡献指南](CONTRIBUTING.md)

## 许可证

本项目以 [Apache License 2.0](LICENSE) 发布。

第三方组件（`third_party/` 子模块）遵循各自许可证：

| 组件 | 许可证 |
|------|--------|
| [llama.cpp](https://github.com/ggerganov/llama.cpp) | MIT |
| [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx) | Apache-2.0 |
| [miniaudio](https://github.com/mackron/miniaudio) | MIT-0 / 公有领域 |
| [speexdsp](https://github.com/xiph/speexdsp) | BSD-3-Clause |

模型文件需自行下载（见上文），其使用受各自模型许可证约束。
