# 系统架构

## 概述

目标：在 MilkV Jupiter M1 (Spacemit X60, 8核@1.6GHz, 16GB RAM, BianbuOS 2.0) 上部署中文语音助手。

流水线：`VAD 触发 → 录音 → 离线 ASR → LLM → 流式 TTS → 播放 → 循环`

## 技术选型

| 模块 | 技术栈 | 配置 | 说明 |
|------|--------|------|------|
| 音频采集 | miniaudio + ALSA | 16kHz 单声道 f32, 环形缓冲 65536 帧 | x86: `default` 设备; RISC-V: 板子 CARD 名 |
| 音频播放 | miniaudio + ALSA | 8kHz 双声道, `--play-rate` 可配 | 当前 8kHz 为实测优化值 |
| VAD | WebRTC VAD (自编译 C 源码) | 16k/30ms 帧, QUALITY 模式 | 能量预过滤 + 噪声底自适应 |
| Silero VAD | sherpa-onnx | silero_vad.onnx | 可选替换, 带预录音缓冲 |
| ASR | sherpa-onnx SenseVoice int8 | 229MB, zh+itn | 离线批式, RTF 0.3-0.5 (RISC-V) |
| LLM | llama.cpp | Qwen3.5-0.8B-Q4_0 | KV 滑动窗口 + think 屏蔽, 1-1.4 tok/s (RISC-V) |
| TTS | sherpa-onnx icefall VITS | zh-aishell3 | 句式流水线并行合成 |
| 加速 | GGML_RVV + SpacemiT IME1 + SpacemiT ORT | RISC-V 专属 | 向量扩展 + 硬件矩阵单元 |

## 状态机

```
IDLE → RECORDING → GENERATING → PLAYBACK → IDLE
```

- **IDLE**: 等待语音, VAD 连续监测
- **RECORDING**: 录音, VAD 端点检测
- **GENERATING**: LLM 流式生成, TTS 流水线并行合成
- **PLAYBACK**: 等待播放排空, 空格可打断

## 构建系统

CMake 交叉编译, 双架构自适应:

- **x86**: AVX2/SSE4.2/FMA 加速
- **RISC-V**: GGML_RVV + SpacemiT IME1 + SpacemiT ORT

工具链: `/opt/spacemit/bin/riscv64-unknown-linux-gnu-*`, march: `rv64gcv_zvfh`

### RISC-V 加速选项

```
GGML_RVV=ON
GGML_RV_ZFH=ON
GGML_RV_ZICBOP=ON
GGML_RV_ZIHINTPAUSE=ON
GGML_CPU_RISCV64_SPACEMIT=ON
ggml-cpu: -march=rv64gc_zfh_v_zvfh_zicbop_zihintpause_xsmtvdotii
SHERPA_ONNX_ENABLE_SPACEMIT=ON
```

## 性能指标

| 环节 | x86 | RISC-V (预估) |
|------|-----|---------------|
| LLM 0.8B Q4_0 | ~8.5 tok/s | 1.0-1.4 tok/s |
| ASR SenseVoice | RTF 0.019 | RTF 0.3-0.5 |
| TTS 20字句子 | ~200ms | 1-2s |

## 运行模式

- **VAD 模式** (默认): 自动语音触发
- **MANUAL 模式**: 按住空格录音

```bash
./build/voice_bot --vad                    # VAD 模式
./build/voice_bot --manual                 # 手动模式
./build/voice_bot --test-llm "你好"        # LLM 自测
./build/voice_bot --test-asr audio.wav     # ASR 自测
```

## 模块详解

### VAD (`include/VAD.hpp`, `src/VAD.cpp`)

WebRTC VAD 封装:
- 双层过滤: RMS 能量预过滤 + WebRTC VAD 频谱检测
- 噪声底自适应 (EMA) + 校准阶段 (1.5s)
- 端点检测: 确认语音后持续静音超时判定端点
- 静音裁剪: 首尾静音段移除

### ASR (`include/ASR.hpp`, `src/ASR.cpp`)

- **OfflineASR**: SenseVoice int8 离线批式, 带逆文本正则化 (ITN)
- **StreamingASR**: zipformer2 流式识别 (已废弃但代码保留)
- **ASRContext**: whisper.cpp 备用

### LLM (`include/LLM.hpp`, `src/LLM.cpp`)

llama.cpp 封装:
- System Prompt 钉在 KV 头部, 滑动窗口只裁剪对话
- logit bias 屏蔽 `<think>` 标签, 强制非思考模式
- abort 回调支持中途打断
- decode 失败自动重建 context (混合架构模型兼容)

### TTS (`include/TTS.hpp`, `src/TTS.cpp`)

生产者-消费者流水线:
```
LLM 回调 → [句子队列(max=8)] → TTS 线程 → audio_dev.queueAudio() → 播放
```
- LLM 按标点分句推入队列
- TTS 工作线程合成后直接喂播放设备
- 降低首句响应延迟

### 音频设备 (`include/AudioDevice_v2.1.hpp`, `src/AudioDevice_v2.1.cpp`)

miniaudio 封装:
- 环形缓冲区 (65536 帧 ≈ 4s)
- 非阻塞键盘输入 (termios)
- 跨架构设备名适配
