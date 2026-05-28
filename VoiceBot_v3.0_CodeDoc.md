# VoiceBot v3.0 代码解析

> 基于 RISC-V 平台的本地语音对话机器人，完整实现语音输入→识别→推理→合成→播放的端到端闭环。

---

## 1. 项目架构总览

```
VoiceAssistant/
├── CMakeLists.txt                  # 构建配置（自动识别 x86/RISC-V）
├── toolchain-riscv.cmake           # RISC-V 交叉编译工具链
├── src/
│   ├── main.cpp                    # 主程序（状态机驱动）
│   ├── AudioDevice_v2.1.cpp/hpp    # 音频硬件抽象层
│   ├── VAD.cpp/hpp                 # 语音活动检测
│   ├── ASR.cpp/hpp                 # 语音识别
│   ├── LLM.cpp/hpp                 # 大语言模型推理
│   └── TTS.cpp/hpp                 # 语音合成（含流水线）
├── third_party/
│   ├── llama.cpp/                  # LLM 推理引擎
│   ├── whisper.cpp/                # ASR 推理引擎
│   ├── sherpa-onnx/                # TTS 推理引擎
│   ├── miniaudio/                  # 跨平台音频库
│   └── vad/                        # WebRTC VAD 源码
└── models/                         # 模型文件目录
    ├── ggml-tiny.bin               # Whisper tiny 模型
    ├── Qwen3VL-2B-Instruct-Q4_K_M.gguf  # LLM 模型
    └── kokoro-int8-multi-lang-v1_1/      # TTS 模型
```

### 数据流

```
麦克风 → [AudioDevice 录音] → [VAD 端点检测] → [ASR 语音识别]
                                                    ↓
                                              [LLM 文本生成]
                                                    ↓
播放 ← [AudioDevice 播放] ← [TTS 语音合成] ← 逐句推送
```

### 关键设计：LLM-TTS 流水线并行

LLM 逐 token 生成文本，每检测到句号/问号等标点时，将完整句子推入 TTS 队列。TTS 在独立线程中消费队列、合成音频并喂入播放设备。**LLM 生成与 TTS 合成并行执行**，减少总延迟。

---

## 2. 主程序 main.cpp

### 2.1 状态机

主循环由 5 状态有限状态机驱动：

```
IDLE ──(VAD检测到语音/空格按下)──→ RECORDING
RECORDING ──(VAD端点/空格松开)──→ RECOGNIZING
RECOGNIZING ──(识别结果非空)──→ GENERATING
GENERATING ──(LLM+TTS完成)──→ PLAYBACK
PLAYBACK ──(播放完毕/打断)──→ IDLE
```

| 状态 | 职责 | 关键操作 |
|------|------|---------|
| `IDLE` | 等待用户说话 | VAD 模式下持续录音+检测；手动模式等待空格 |
| `RECORDING` | 采集用户语音 | VAD 模式下持续采集直到端点；手动模式等待空格松开 |
| `RECOGNIZING` | 语音转文字 | 调用 `asr.transcribe()`，结果过短则回退 IDLE |
| `GENERATING` | LLM 生成 + TTS 合成 | 启动 TTS 流水线，LLM 逐 token 回调中切句推送 |
| `PLAYBACK` | 等待播放完成 | 检测缓冲区是否播完，同时支持 VAD 打断 |

### 2.2 运行模式

```cpp
enum class RunMode { MANUAL, VAD };
```

- **VAD 模式**（默认）：自动检测语音起止，支持播放期间打断（barge-in）
- **手动模式**：按住空格录音，松开结束

命令行参数：`./voice_bot [--manual|--vad] [--help]`

### 2.3 打断机制（Barge-in）

使用独立的 `VADDetector` 实例（`barge_in_vad`），与主流程 VAD 互不干扰：

- **GENERATING 阶段**：LLM 回调中设置 `barge_in_detected_in_callback` 标志位，LLM 生成完成后由主循环确认打断
- **PLAYBACK 阶段**：主循环中持续调用 `detectBargeIn()` 检测用户语音
- 打断触发后：停止 TTS、录音、播放，清空所有缓冲区，回到 IDLE

线程安全设计：LLM 回调运行在独立线程，仅设置 `std::atomic<bool>` 标志位，所有 AudioDevice/VAD 操作由主循环执行。

### 2.4 LLM 回调中的切句逻辑

```cpp
llm.generate_response(user_text, [&](std::string token) {
    // 1. 过滤 <think/> 标签（Qwen3 思考过程）
    // 2. 非思考内容累积到 sentence_buffer
    // 3. 检测到句号/问号/感叹号等标点 → 推入 TTS 队列
    // 4. 清空 sentence_buffer，等待下一句
});
```

支持的切句标点：`。！？.!?` 和换行符。推送前检查句子是否包含非空白字符，避免推送空句。

---

## 3. AudioDevice 模块

**文件**：`AudioDevice_v2.1.cpp` / `AudioDevice_v2.1.hpp`

### 3.1 音频参数

```cpp
struct AudioFormat {
    static constexpr int sample_rate = 16000;    // 录音采样率（喂给 VAD/ASR）
    static constexpr int play_rate = 22050;       // 播放采样率（TTS 输出）
    static constexpr int channels = 1;            // 录音声道数
    static constexpr int play_channels = 2;       // 播放声道数（立体声）
    static constexpr int buffer_frames = 32768;   // 环形缓冲区帧数
    static constexpr ma_format format = ma_format_f32;  // 采样格式
};
```

> **注意**：`sample_rate = 16000` 是经过 `fetchRecordedData()` 内部重采样后的输出采样率。实际 USB 麦克风硬件采样率为 44100Hz，在 `fetchRecordedData()` 中做 44100→16000 线性插值重采样。

### 3.2 硬件设备绑定

录音和播放设备通过 ALSA 设备名硬编码绑定，避免 USB 口换位导致卡号变化：

```cpp
// 录音设备：USB 麦克风
strcpy(capture_device_id.alsa, "plughw:CARD=Device_1,DEV=0");

// 播放设备：USB 扬声器
strcpy(playback_device_id.alsa, "plughw:CARD=Device,DEV=0");
```

### 3.3 核心接口

| 方法 | 功能 |
|------|------|
| `startRecording()` / `stopRecording()` | 启停录音设备 |
| `startPlaying()` / `stopPlaying()` | 启停播放设备 |
| `isRecording()` / `isPlaying()` | 查询设备状态 |
| `fetchRecordedData()` | 抽干录音环形缓冲区，返回重采样后的 float 数据 |
| `queueAudio(pcm_data)` | 将 mono float 音频转 stereo 后写入播放环形缓冲区 |
| `isPlayBufferEmpty()` | 检查播放缓冲区是否为空 |
| `processInput()` | 处理键盘输入（0=无, 1=按住空格, 2=ESC, 3=松开空格） |

### 3.4 数据流细节

**录音路径**：
```
USB 麦克风(44100Hz) → captureCallback → capture_rb(环形缓冲区)
→ fetchRecordedData() → 44100→16000 重采样 → 返回 float vector
```

**播放路径**：
```
queueAudio(mono float) → mono→stereo 复制 → writePlayData → play_rb(环形缓冲区)
→ playCallback → USB 扬声器(22050Hz stereo)
```

### 3.5 键盘输入

`processInput()` 使用 termios 将终端设为原始模式（非阻塞读取），实现空格按住/松开检测。按住空格 600ms 内持续返回 1，超时后返回 3（松开）。ESC 返回 2。

---

## 4. VAD 模块

**文件**：`VAD.cpp` / `VAD.hpp`

### 4.1 双层过滤架构

```
原始音频帧 → [RMS 能量检查] → [WebRTC VAD 频谱检查] → 最终判定
```

只有能量和频谱**同时**判定为语音时，才认为是真正的语音。能量预过滤可有效抑制风扇噪声等低能量干扰。

### 4.2 端点检测状态机

```
SILENCE ──(语音帧)──→ SPEECH ──(连续语音≥450ms)──→ CONFIRMED
   ↑                     |                              |
   |                     ↓                              ↓
   └──(静音≥240ms)──────┘                    ENDPOINT ←──(静音≥800ms)
                                               ↓
                                          reset() → SILENCE
```

| 状态 | 含义 |
|------|------|
| `SILENCE` | 当前为静音 |
| `SPEECH` | 检测到语音，但尚未超过最短确认时长 |
| `CONFIRMED` | 已确认有效语音（连续语音≥450ms） |
| `ENDPOINT` | 确认语音后出现持续静音≥800ms，判定说话结束 |

### 4.3 自适应噪声底

- **校准阶段**：启动后前 1.5 秒（50帧×30ms）仅测量噪声底，不触发状态转换
- **EMA 平滑**：`noise_floor = α × noise_floor + (1-α) × rms`，α=0.97（慢速适应）
- **有效阈值**：`effective_threshold = max(绝对阈值, noise_floor × SNR倍数)`
- **说话期间**：噪声底只允许下降不允许上升，避免语音帧拉高噪声底

### 4.4 核心接口

| 方法 | 功能 |
|------|------|
| `init(sample_rate, mode)` | 初始化 VAD，设置采样率和灵敏度模式 |
| `reset()` | 重置状态机（保留噪声底和校准状态） |
| `fullReset()` | 完全重置（含噪声底和校准） |
| `processFrame(data, len)` | 处理一帧音频，返回是否为语音 |
| `getSpeechState()` | 获取当前状态 |
| `isEndpoint()` | 是否检测到端点 |
| `trimSilence(audio, sr)` | 静态方法，裁剪音频首尾静音段 |

### 4.5 模块级辅助函数

| 函数 | 功能 |
|------|------|
| `pollVAD(audio_dev, vad, out_buffer, residual)` | 从录音设备取数据，逐帧送入 VAD，追踪语音确认和端点事件。处理帧对齐（residual buffer 保留不足一帧的残留数据） |
| `detectBargeIn(audio_dev, barge_in_vad, residual)` | 从录音设备取数据，逐帧送入打断专用 VAD，检测到 CONFIRMED 即返回 true |

---

## 5. ASR 模块

**文件**：`ASR.cpp` / `ASR.hpp`

### 5.1 概述

封装 whisper.cpp，将 float32 音频数据转为文字。

### 5.2 核心接口

| 方法 | 功能 |
|------|------|
| `load_model(path)` | 加载 Whisper GGML 模型（支持 mmap 加速加载） |
| `transcribe(audio_data)` | 将 16kHz float32 音频转写为文字 |

### 5.3 推理参数

```cpp
wparams.language = "zh";           // 强制中文识别
wparams.single_segment = true;     // 单片段模式（一句话一句话录的）
wparams.print_progress = false;    // 不打印进度条
wparams.print_special = false;     // 不打印 <SOT> 等特殊符号
wparams.sampling_strategy = WHISPER_SAMPLING_GREEDY;  // 贪心解码（比 beam search 快）
```

### 5.4 数据流

```
16kHz float32 音频 → whisper_full() → 遍历 segments → 拼接文字
```

---

## 6. LLM 模块

**文件**：`LLM.cpp` / `LLM.hpp`

### 6.1 概述

封装 llama.cpp，实现流式文本生成。支持多轮对话（KV Cache 复用）和滑动窗口上下文回收。

### 6.2 核心接口

| 方法 | 功能 |
|------|------|
| `load_model(path)` | 加载 GGUF 格式模型 |
| `generate_response(prompt, on_token)` | 流式生成回答，每生成一个 token 调用回调 |

### 6.3 推理配置

```cpp
ctx_params.n_ctx = 4096;       // 最大上下文长度
ctx_params.n_threads = 4;      // 推理线程数

// 采样器链
sampler: Temperature(0.7) → TopP(0.9) → TopK(40) → Distribution
```

### 6.4 多轮对话与记忆路由

```cpp
if (n_past == 0) {
    // 第一轮：冷启动，加载 System Prompt
    formatted = "<|im_start|>system\n你叫做小萨...<|im_end|>\n<|im_start|>user\n" + prompt + ...
    add_special = true;  // 添加 BOS token
} else {
    // 后续轮：热运行，只追加 User Prompt
    formatted = "<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n"
    add_special = false;
}
```

System Prompt 内容：角色名为"小萨"，要求简短回答、口语化、数字用中文/英文读法、不用 emoji、极度精简。

### 6.5 KV Cache 滑动窗口回收

当上下文接近 `max_context` 上限时，自动回收最早的 KV Cache：

```cpp
sliding_window_evict(tokens_to_add);
```

- 保留最近 `sliding_window_keep` 个 token 的 KV Cache
- 丢弃最早的 token，将剩余部分平移
- 如果当前上下文已经很短无法裁剪，则清空 KV Cache 重新开始

### 6.6 生成循环

```
tokenize(prompt) → 填入 batch → llama_decode() → 采样新 token
    ↑                                                    |
    |____________________________________________________|
                                                         |
                                            遇到 EOS 或超过 max_context 则退出
```

每个生成的 token 通过 `on_token(piece)` 回调传给调用者。

### 6.7 Qwen3 思考过程处理

LLM 回调中检测 `<think` 和 `</think` 标签：
- 思考阶段：灰色输出到终端，不推入 TTS
- 回答阶段：正常输出并推入 TTS 队列

---

## 7. TTS 模块

**文件**：`TTS.cpp` / `TTS.hpp`

### 7.1 概述

封装 sherpa-onnx 的 Kokoro TTS 模型，实现文本→语音合成。包含两个类：

- **`TTSContext`**：底层 TTS 引擎封装，负责模型加载和单句合成
- **`TTSPipeline`**：流水线管理器，在独立线程中消费句子队列，合成后直接喂入播放设备

### 7.2 TTSContext

| 方法 | 功能 |
|------|------|
| `load_model(model_dir)` | 加载 Kokoro INT8 模型（model.int8.onnx + voices.bin + tokens.txt + lexicon + espeak-ng-data） |
| `synthesize(text)` | 将文本合成为 float32 音频数据，speaker_id=12, speed=1.0 |

模型配置：
```cpp
config.model.kokoro.model = model_dir + "/model.int8.onnx";
config.model.num_threads = 4;
config.max_num_sentences = 1;  // 逐句合成
```

调试功能：`synthesize()` 内部会将合成结果保存为 `/tmp/tts_debug_stereo.wav`，方便排查音质问题。

### 7.3 TTSPipeline

| 方法 | 功能 |
|------|------|
| `init(model_dir)` | 初始化 TTS 引擎 |
| `start(audio_dev)` | 启动 TTS 工作线程，清空残留队列 |
| `pushSentence(sentence)` | 推入一句待合成的文本（有界队列，满时阻塞） |
| `finish()` | 推入结束标记，等待 TTS 线程处理完所有句子 |
| `stop()` | 强制停止 TTS 线程，清空队列 |

### 7.4 流水线工作流程

```
主线程 (LLM 回调)                    TTS 线程
    │                                   │
    ├── pushSentence("你好。") ──────→ sentence_queue_
    │                                   ├── 取出句子
    │                                   ├── synthesize("你好。")
    │   pushSentence("我是小萨。") ──→  ├── queueAudio(audio_data)
    │                                   ├── 取出句子
    │                                   ├── synthesize("我是小萨。")
    ├── finish() ──→ END_MARKER ─────→  ├── queueAudio(audio_data)
    │                                   ├── 取出 END_MARKER → 退出
    └── join() ←────────────────────────┘
```

### 7.5 有界队列

```cpp
static constexpr size_t MAX_SENTENCE_QUEUE_SIZE = 10;
```

队列满时 `pushSentence()` 阻塞等待 TTS 线程消费，防止 LLM 生成过快导致内存暴涨。

### 7.6 性能监控

TTS 工作线程每次合成后打印耗时和音频时长，并标注是否慢于实时：

```
[TTS] "你好。" 合成 234ms, 音频 0.8s ✓
[TTS] "我是小萨，很高兴认识你。" 合成 1500ms, 音频 1.2s ⚠️慢于实时
```

---

## 8. CMakeLists.txt 构建系统

### 8.1 架构自动识别

```cmake
if(ARCH_LOWER MATCHES "^(x86_64|amd64|i686|i386|x86)$")
    set(TARGET_ARCH "x86")
    # 启用 AVX2 / SSE4.2 / FMA
elseif(ARCH_LOWER MATCHES "^(riscv64|riscv32|riscv)$")
    set(TARGET_ARCH "riscv")
    # -march 由 toolchain 文件控制
endif()
```

### 8.2 第三方库集成

| 库 | 用途 | 特殊配置 |
|----|------|---------|
| llama.cpp | LLM 推理 | RISC-V 下关闭 CUDA/BLAS/Metal 等 |
| whisper.cpp | ASR 推理 | RISC-V 下启用 `GGML_RVV=ON` |
| sherpa-onnx | TTS 推理 | RISC-V 下启用 `SHERPA_ONNX_ENABLE_SPACEMIT=ON` + `BUILD_SHARED_LIBS=ON` |
| miniaudio | 音频 I/O | header-only，仅设包含路径 |
| WebRTC VAD | 语音检测 | 从源码编译为静态库 `webrtc-vad` |

### 8.3 RISC-V 特殊处理

- **SpacemiT ORT**：启用后链接 `libonnxruntime.so` + `libspacemit_ep.so`，自动检测 X60 启用 RVV+IME 加速
- **RPATH**：设置 `BUILD_RPATH` 和 `INSTALL_RPATH` 为 `$ORIGIN/lib`，确保板子上从可执行文件同目录的 `lib/` 子目录查找 .so
- **动态链接**：SpacemiT ORT 要求 `BUILD_SHARED_LIBS=ON`，导致 llama.cpp/whisper.cpp 也编译为 .so

### 8.4 链接关系

```
voice_bot
├── whisper (静态/动态)
├── llama (静态/动态)
├── sherpa-onnx-c-api (动态，RISC-V 下依赖 libonnxruntime.so + libspacemit_ep.so)
├── webrtc-vad (静态)
├── pthread, dl
├── ALSA (如果找到)
└── PulseAudio (如果找到)
```
