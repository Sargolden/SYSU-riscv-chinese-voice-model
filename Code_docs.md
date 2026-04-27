# Voice Bot 代码逻辑解读文档

> 本文档面向团队成员，帮助快速理解整个语音对话机器人的代码架构与逻辑。  
> 建议阅读顺序：先通读"系统总览"，再按模块顺序阅读，最后阅读主程序。

---

## 一、系统总览

### 1.1 项目定位

本项目是一个**本地运行的实时语音对话机器人**（Voice Bot），实现了完整的"听 → 懂 → 想 → 说"闭环：

```
麦克风录音 → 语音活动检测(VAD) → 语音识别(ASR) → 大语言模型(LLM) → 语音合成(TTS) → 扬声器播放
```

所有推理均在本地完成，不依赖云端 API，适合对隐私和延迟有要求的场景。

### 1.2 技术栈一览

| 模块 | 功能 | 核心依赖 | 模型 |
|------|------|----------|------|
| AudioDevice | 音频录制与播放 | miniaudio | — |
| VAD | 语音活动检测 / 端点检测 | WebRTC VAD | — (信号处理算法) |
| ASR | 语音转文字 | whisper.cpp | ggml-small-q5_1.bin |
| LLM | 文本生成 | llama.cpp | Qwen3-8B-Q5_K_M.gguf |
| TTS | 文字转语音 | sherpa-onnx | kokoro-multi-lang-v1_1 |

### 1.3 文件结构

```
├── main.cpp                  # 主程序：状态机 + 管线编排
├── AudioDevice_v2.1.cpp/hpp  # 音频设备封装（录音 + 播放）
├── VAD.cpp/hpp               # 语音活动检测
├── ASR.cpp/hpp               # 语音识别
├── LLM.cpp/hpp               # 大语言模型推理
└── TTS.cpp/hpp               # 语音合成
```

### 1.4 数据流全景图

```
┌──────────────────────────────────────────────────────────────────────┐
│                          主循环 (main.cpp)                           │
│                                                                      │
│  ┌─────────┐    ┌───────────┐    ┌─────────────┐    ┌────────────┐  │
│  │  IDLE    │───→│ RECORDING │───→│ RECOGNIZING │───→│ GENERATING │  │
│  │ 等待输入  │    │ 录音中     │    │ 语音识别     │    │ LLM生成     │  │
│  └─────────┘    └───────────┘    └─────────────┘    └─────┬──────┘  │
│       ↑                                                    │         │
│       │              ┌─────────────┐                       │         │
│       └──────────────│  PLAYBACK   │←──────────────────────┘         │
│                      │ 播放TTS音频  │                                   │
│                      └─────────────┘                                   │
└──────────────────────────────────────────────────────────────────────┘

数据流向:
  麦克风 → [AudioDevice录音] → [VAD检测] → float音频缓冲区
                                            ↓
  扬声器 ← [AudioDevice播放] ← [TTS合成] ← [LLM生成] ← [ASR识别]
```

---

## 二、模块详解

---

### 2.1 AudioDevice 模块（AudioDevice_v2.1.cpp）

#### 2.1.1 模块职责

AudioDevice 是整个系统的"耳朵"和"嘴巴"，负责：
- **录音**：从麦克风采集音频数据，写入环形缓冲区
- **播放**：从环形缓冲区读取音频数据，送入扬声器
- **键盘输入**：检测空格键的按下/松开（手动模式用）

底层使用 **miniaudio** 库（单头文件跨平台音频库），通过 **PCM 环形缓冲区（Ring Buffer）** 实现录音回调和主线程之间的线程安全数据传递。

#### 2.1.2 关键常量（AudioFormat 命名空间）

| 常量 | 含义 | 典型值 |
|------|------|--------|
| `sample_rate` | 录音采样率 | 16000 Hz |
| `play_rate` | 播放采样率 | 24000 Hz（Kokoro TTS 输出） |
| `channels` | 录音通道数 | 1（单声道） |
| `play_channels` | 播放通道数 | 1（单声道） |
| `format` | 音频格式 | ma_format_f32（32位浮点） |
| `buffer_frames` | 环形缓冲区帧数 | 决定缓冲区大小 |

> **注意**：`play_rate` 必须与 TTS 模型的输出采样率一致。切换 TTS 模型时（如从 vits 44100Hz 切到 Kokoro 24000Hz），需要同步修改此值。

#### 2.1.3 函数详解

##### `AudioDevice::AudioDevice()` — 构造函数

初始化流程分为两大块：

**录音设备初始化：**
1. 配置录音设备参数（采样率、通道数、格式、回调函数）
2. 预分配录音环形缓冲区内存（`capture_rb_buffer`）
3. 调用 `ma_pcm_rb_init` 创建环形缓冲区
4. 调用 `ma_device_init` 创建录音设备

**播放设备初始化：**
1. 配置播放设备参数（注意播放采样率可能与录音不同）
2. 预分配播放环形缓冲区内存（`play_rb_buffer`）
3. 调用 `ma_pcm_rb_init` 创建环形缓冲区
4. 调用 `ma_device_init` 创建播放设备

最后调用 `init_keyboard()` 将终端设为原始模式（raw mode），以支持非阻塞键盘输入检测。

##### `AudioDevice::~AudioDevice()` — 析构函数

按序释放资源：停止设备 → 释放环形缓冲区 → 恢复终端设置。

##### `AudioDevice::captureCallback()` — 录音回调（静态）

这是 miniaudio 在录音线程中调用的回调函数。当麦克风有新数据时：
1. 通过 `ma_pcm_rb_acquire_write` 获取环形缓冲区的写指针
2. 将麦克风数据 `memcpy` 到环形缓冲区
3. 通过 `ma_pcm_rb_commit_write` 提交写入

> 此函数运行在 miniaudio 的内部录音线程中，必须快速返回，不能做耗时操作。

##### `AudioDevice::playCallback()` — 播放回调（静态）

这是 miniaudio 在播放线程中调用的回调函数。当扬声器需要数据时：
1. 通过 `ma_pcm_rb_acquire_read` 获取环形缓冲区的读指针
2. 将数据 `memcpy` 到输出缓冲区
3. 通过 `ma_pcm_rb_commit_read` 提交读取
4. 如果环形缓冲区数据不足，用静音（零值）填充剩余部分，避免播放噪声

##### `AudioDevice::startRecording()` / `stopRecording()`

启动/停止录音设备。`stopRecording` 会额外重置环形缓冲区（`ma_pcm_rb_reset`），清除残留数据。

##### `AudioDevice::startPlaying()` / `stopPlaying()`

启动/停止播放设备。`startPlaying` 会先重置播放环形缓冲区，确保不会播放上次的残留数据。

##### `AudioDevice::isRecording()` / `isPlaying()`

查询设备当前状态，通过 `ma_device_get_state` 判断设备是否处于 `started` 状态。

##### `AudioDevice::readCaptureData(outputBuffer, frameCount)` — 读取录音数据

主线程调用此函数从录音环形缓冲区中取数据：
1. `ma_pcm_rb_acquire_read` 获取可读数据指针
2. `memcpy` 到调用方提供的缓冲区
3. `ma_pcm_rb_commit_read` 提交读取

返回实际读取的帧数。

##### `AudioDevice::writePlayData(inputBuffer, frameCount)` — 写入播放数据

主线程调用此函数将音频数据写入播放环形缓冲区：
1. `ma_pcm_rb_acquire_write` 获取可写空间指针
2. `memcpy` 数据到环形缓冲区
3. `ma_pcm_rb_commit_write` 提交写入

返回实际写入的帧数（可能小于请求值，如果缓冲区快满了）。

##### `AudioDevice::queueAudio(pcm_data)` — 批量写入播放数据

将一整段 PCM 音频数据写入播放环形缓冲区。这是一个**阻塞式**写入：
- 循环调用 `writePlayData`，每次写入一部分
- 如果缓冲区满了（`actual_written == 0`），休眠 10ms 等待播放设备消费数据
- 直到所有数据写完才返回

> 此函数在 LLM 生成回调中被调用，用于流式送入 TTS 合成的音频片段。

##### `AudioDevice::fetchRecordedData()` — 批量读取录音数据

从录音环形缓冲区中一次性取出所有可用数据：
- 每次尝试读取 256 帧（`CHUNK_FRAMES`）
- 循环读取直到环形缓冲区为空
- 返回拼接后的完整音频数据

##### `AudioDevice::init_keyboard()` / `restore_keyboard()` — 键盘模式切换

- `init_keyboard`：将终端设为原始模式（关闭行缓冲和回显），并将 stdin 设为非阻塞，以便实时检测按键
- `restore_keyboard`：恢复终端原始设置

##### `AudioDevice::processInput()` — 检测键盘输入

检测当前键盘状态，返回值含义：

| 返回值 | 含义 |
|--------|------|
| 0 | 无输入 |
| 1 | 空格键按住中（或松开后 600ms 内的消抖期） |
| 2 | ESC 键按下（退出信号） |
| 3 | 空格键松开（松开超过 600ms 后触发） |

消抖逻辑：松开空格后 600ms 内仍返回 1，避免因按键抖动导致误判。这个 600ms 的窗口期让用户短暂松手也不会中断录音。

##### `AudioDevice::debugPlayBuffer()` — 调试工具

打印播放环形缓冲区的状态信息（可写帧数、可读帧数），用于调试播放问题。

##### `AudioDevice::isPlayBufferEmpty()` — 检查播放缓冲区是否为空

检查播放环形缓冲区中是否还有未播放的数据。主循环在 PLAYBACK 状态中用此函数判断 TTS 音频是否播完。

---

### 2.2 VAD 模块（VAD.cpp）

#### 2.2.1 模块职责

VAD（Voice Activity Detection，语音活动检测）模块负责：
- **逐帧判断**当前音频是语音还是静音
- **端点检测**（Endpoint Detection）：判断用户何时说完一句话
- **静音裁剪**：去除音频首尾的静音段

底层使用 **WebRTC VAD**（Google 开源的高效 VAD 算法），特点是低延迟、低 CPU 占用。

#### 2.2.2 核心状态机

VAD 模块内部维护一个四状态机，用于判断语音的起止：

```
           语音帧                  连续语音帧 ≥ 确认阈值
  SILENCE ────────→ SPEECH ──────────────────────→ CONFIRMED
     ↑                  │                               │
     │                  │ 静音帧                         │ 静音帧
     │                  │ (未确认时直接回静音)              │
     └──────────────────┘                               │
                                                        │ 连续静音帧 ≥ 超时阈值
                                                        ↓
                                                    ENDPOINT
```

| 状态 | 含义 |
|------|------|
| `SILENCE` | 静音状态，未检测到语音 |
| `SPEECH` | 检测到语音，但尚未确认（可能是噪声误触发） |
| `CONFIRMED` | 语音已确认（连续语音帧超过确认阈值） |
| `ENDPOINT` | 端点检测到（确认语音后出现持续静音超过超时阈值） |

**设计意图**：两阶段确认机制避免噪声误触发。短暂噪声只会到 SPEECH 就回到 SILENCE，只有持续语音才会升级到 CONFIRMED。同理，短暂的停顿不会触发 ENDPOINT，只有持续静音才判定用户说完了。

#### 2.2.3 关键参数

| 参数 | 默认值 | 含义 |
|------|--------|------|
| `frame_ms_` | 30ms | 每帧时长（WebRTC VAD 支持 10/20/30ms） |
| `speech_confirm_frames_` | 10帧（300ms） | 连续多少语音帧才确认 |
| `silence_timeout_frames_` | 26帧（≈780ms） | 确认后连续多少静音帧才判定端点 |

> 主程序中会根据实际需求调整这些参数（语音确认改为 100ms，静音超时改为 1200ms）。

#### 2.2.4 函数详解

##### `VADDetector::VADDetector()` — 构造函数

初始化所有成员变量为默认值，VAD 句柄设为 nullptr（延迟到 `init` 中创建）。

##### `VADDetector::~VADDetector()` — 析构函数

释放 WebRTC VAD 实例（`WebRtcVad_Free`）。

##### `VADDetector::init(sample_rate, mode)` — 初始化

1. 调用 `WebRtcVad_Create` 分配 VAD 实例
2. 调用 `WebRtcVad_Init` 初始化实例内部状态
3. 调用 `WebRtcVad_set_mode` 设置灵敏度模式：
   - `VADMode::QUALITY`（0）：最严格，误触发少，但可能漏检轻声
   - `VADMode::LOW_BITRATE`（1）：中等
   - `VADMode::AGGRESSIVE`（2）：较宽松
   - `VADMode::LOW_QUALITY`（3）：最宽松，容易误触发但不会漏检
4. 根据帧长计算每帧采样数，以及确认帧数和超时帧数

##### `VADDetector::reset()` — 状态重置

将状态机归零（回到 SILENCE），清空所有帧计数器，并重新初始化 VAD 实例的内部特征缓存。在每次新的录音会话开始时调用。

##### `VADDetector::processFrame(float_data, num_samples)` — 逐帧检测

这是 VAD 的核心函数，每收到一帧音频数据调用一次：

1. **帧长校验**：确保输入帧长与初始化时一致
2. **格式转换**：将 float32 音频转换为 int16（WebRTC VAD 只接受 int16 输入）
3. **VAD 检测**：调用 `WebRtcVad_Process`，返回 1 表示语音，0 表示静音
4. **状态机更新**：
   - 语音帧：递增 `speech_frames_`，清零 `silence_frames_`，根据条件升级状态
   - 静音帧：递增 `silence_frames_`，清零 `speech_frames_`，根据条件降级状态或触发端点

返回当前帧是否为语音（bool）。

##### `VADDetector::getSpeechState()` / `isEndpoint()` / `isSpeech()` — 状态查询

- `getSpeechState()`：返回当前完整状态
- `isEndpoint()`：是否检测到端点（用户说完了）
- `isSpeech()`：是否正在说话（SPEECH 或 CONFIRMED 状态）

##### `VADDetector::setSpeechConfirmMs(ms)` / `setSilenceTimeoutMs(ms)` / `setFrameLengthMs(ms)` — 参数配置

动态调整确认阈值和超时阈值，单位为毫秒，内部自动转换为帧数。

##### `VADDetector::getFrameSamples()` — 获取每帧采样数

主程序用此值来按帧切分音频数据送入 VAD。

##### `VADDetector::trimSilence(audio, sample_rate, vad_mode)` — 静音裁剪（静态方法）

这是一个独立的工具函数，不依赖 VADDetector 实例：

1. 创建临时 VAD 实例
2. **从头部扫描**：逐帧检测，找到第一个语音帧的位置（`first_speech`）
3. **从尾部扫描**：逐帧检测，找到最后一个语音帧的位置（`last_speech`）
4. 返回 `first_speech` 到 `last_speech` 之间的音频数据

用途：在录音结束后裁剪首尾静音，减少 ASR 处理的无效数据量。

##### `VADDetector::floatToInt16(src, dst, count)` — 内部工具（私有）

将 float32 音频数据转换为 int16：
1. 限幅到 [-1.0, 1.0] 范围
2. 乘以 32767 映射到 int16 范围

---

### 2.3 ASR 模块（ASR.cpp）

#### 2.3.1 模块职责

ASR（Automatic Speech Recognition，自动语音识别）模块负责将音频数据转换为文字。底层使用 **whisper.cpp**（OpenAI Whisper 模型的 C/C++ 推理实现）。

#### 2.3.2 函数详解

##### `ASRContext::ASRContext()` — 构造函数

空构造，模型延迟到 `load_model` 中加载。

##### `ASRContext::~ASRContext()` — 析构函数

释放 Whisper 上下文（`whisper_free`）。

##### `ASRContext::load_model(model_path)` — 加载模型

1. 获取默认上下文参数（`whisper_context_default_params`）
2. 从文件加载模型（`whisper_init_from_file_with_params`），内部使用 mmap 加速加载
3. 配置推理参数（`whisper_full_default_params`）：
   - **采样策略**：`WHISPER_SAMPLING_GREEDY`（贪心解码，比 beam search 更快，适合实时交互）
   - `print_progress = false`：不打印进度条
   - `print_special = false`：不打印 `<SOT>` 等特殊标记
   - `language = "auto"`：自动语言检测（也可强制设为 "zh"）
   - `single_segment = true`：单片段模式（因为每次输入就是一句话）

##### `ASRContext::transcribe(audio_data)` — 语音识别

1. 校验模型已加载、音频数据非空
2. 调用 `whisper_full` 执行推理（**阻塞操作**，耗时几百毫秒到几秒）
3. 遍历所有输出片段（`whisper_full_n_segments`），拼接文本结果
4. 返回识别文本

> Whisper 可能将一句话分成多个 segment，所以需要遍历拼接。在 `single_segment = true` 模式下通常只有一个 segment。

---

### 2.4 LLM 模块（LLM.cpp）

#### 2.4.1 模块职责

LLM（Large Language Model，大语言模型）模块负责根据用户输入生成回复文本。底层使用 **llama.cpp**（GGUF 格式模型的高效推理引擎），当前加载的是 **Qwen3-8B** 模型。

#### 2.4.2 核心设计

**流式生成（Streaming）**：LLM 逐 token 生成文本，每生成一个 token 就通过回调函数 `on_token` 通知调用方。这使得主程序可以在 LLM 还在生成时就开始 TTS 合成，显著降低首字延迟。

**KV Cache 记忆机制**：通过 `n_past` 指针维护 KV Cache 的写入位置，历史对话的 KV Cache 被保留，后续对话只需编码新的 token，避免重复计算。当 KV Cache 接近上下文窗口上限时，自动清空并重新开始。

**ChatML 格式**：使用 `<|im_start|>` / `<|im_end|>` 标记的 ChatML 对话格式，与 Qwen 模型的训练格式一致。

#### 2.4.3 函数详解

##### `LLMContext::LLMContext()` — 构造函数

初始化 llama.cpp 后端（`llama_backend_init`），必须在使用任何 llama.cpp 功能之前调用。

##### `LLMContext::~LLMContext()` — 析构函数

按序释放资源：采样器 → 上下文 → 模型 → 后端。

##### `LLMContext::load_model(model_path)` — 加载模型

1. 加载 GGUF 模型文件（`llama_model_load_from_file`）
2. 创建推理上下文（`llama_init_from_model`），配置：
   - `n_ctx = max_context`（默认 4096）：上下文窗口大小
   - `n_threads = 4`：推理线程数
3. 创建采样器链（Sampler Chain）：
   - **Temperature = 0.7**：控制随机性，值越低越确定
   - **Top-P = 0.9**：核采样，从概率累积前 90% 的 token 中采样
   - **Top-K = 40**：只从概率最高的 40 个 token 中采样
   - **Dist**：最终随机采样（使用默认种子）

##### `LLMContext::tokenize(text, add_special, parse_special)` — 文本分词

将文本转换为 token ID 序列：
1. 预分配缓冲区（文本长度 + 可能的特殊 token）
2. 调用 `llama_tokenize`，如果缓冲区不够则重新分配再试
3. 返回 token ID 向量

参数说明：
- `add_special`：是否添加 BOS 等特殊 token（首轮对话需要，后续不需要）
- `parse_special`：是否解析文本中的特殊标记（如 `<|im_start|>`）

##### `LLMContext::token_to_str(token)` — Token 转文本

将单个 token ID 转换回文本字符串。用于将生成的 token 输出给用户。

##### `LLMContext::generate_response(prompt, on_token)` — 生成回复（核心函数）

这是 LLM 模块最核心的函数，实现了完整的流式生成逻辑：

**第一步：记忆路由（Memory Routing）**

根据 `n_past` 判断当前是首轮对话还是后续对话：

- **首轮（n_past == 0）**：冷启动，需要拼接完整的 System Prompt + User Prompt：
  ```
  <|im_start|>system
  你叫做小萨，是用户的生活朋友。请简短但温柔随和而耐心地回答用户的问题...
  <|im_end|>
  <|im_start|>user
  {用户输入}
  <|im_end|>
  <|im_start|>assistant
  <think/>
  ```
  注意首轮会在 assistant 回复前插入空的 `<think/>` 标签，引导模型跳过思考过程直接回答。

- **后续轮（n_past > 0）**：热运行，只需追加新的 User Prompt：
  ```
  <|im_start|>user
  {用户输入}
  <|im_end|>
  <|im_start|>assistant
  ```
  历史对话的 KV Cache 已保留，无需重复编码。

**第二步：溢出保护（Overflow Protection）**

如果 `n_past + 新token数 + 200（安全余量） > max_context`，说明 KV Cache 快满了：
1. 清空 KV Cache（`llama_memory_seq_rm`）
2. 重置 `n_past = 0`
3. 递归调用 `generate_response`，作为全新的首轮对话重新开始

**第三步：Batch 填充**

将 token 序列填入 `llama_batch` 结构体：
- 每个 token 的位置（`pos`）= `n_past + i`（绝对物理地址）
- 序列 ID 设为 0（单序列对话）
- 只有最后一个 token 需要计算 logits（`logits = true`）

**第四步：自回归生成循环**

```
while (true):
    1. 解码当前 batch（llama_decode）
    2. 更新 n_past 写指针
    3. 采样下一个 token（llama_sampler_sample）
    4. 如果是结束符（EOS），跳出循环
    5. 将 token 转为文本，调用 on_token 回调
    6. 将新 token 填入 batch，准备下一轮解码
    7. 安全检查：n_past 接近上限时强制退出
```

关键细节：
- 解码完成后 `n_past += batch.n_tokens`，KV Cache 写指针后移
- 新生成的 token 位置就是当前 `n_past` 的位置
- 结束符不进入 KV Cache（遇到就跳出）
- 双重保险：即使模型没有生成结束符，`n_past > max_context - 10` 时也会强制停止

---

### 2.5 TTS 模块（TTS.cpp）

#### 2.5.1 模块职责

TTS（Text-to-Speech，文本转语音）模块负责将文本转换为音频数据。底层使用 **sherpa-onnx**（Kunagai 开源的 ONNX 推理 TTS 引擎），当前加载的是 **Kokoro** 多语言模型。

#### 2.5.2 函数详解

##### `TTSContext::TTSContext()` / `~TTSContext()` — 构造/析构

构造函数为空，析构时释放 sherpa-onnx TTS 实例（`SherpaOnnxDestroyOfflineTts`）。

##### `TTSContext::load_model(model_dir)` — 加载模型

当前使用 **Kokoro** 模型（代码中保留了 vits 的注释代码，方便切换）：

配置项说明：
| 配置 | 路径 | 含义 |
|------|------|------|
| `kokoro.model` | model.onnx | Kokoro 模型文件 |
| `kokoro.voices` | voices.bin | 声音嵌入文件（多音色） |
| `kokoro.tokens` | tokens.txt | 词表映射 |
| `kokoro.lexicon` | lexicon-zh.txt, lexicon-us-en.txt | 中英文发音词典（逗号分隔支持多词典） |
| `kokoro.data_dir` | espeak-ng-data | 音素规则数据 |
| `kokoro.dict_dir` | dict | 分词词典 |
| `rule_fsts` | date-zh.fst | 中文日期等规则转换 |
| `num_threads` | 2 | 推理线程数 |
| `max_num_sentences` | 1 | 每次最多处理的句子数 |

> **重要提醒**（代码注释中也标注了）：切换 TTS 模型时，必须同步修改 `AudioFormat::play_rate`。vits 输出 44100Hz，Kokoro 输出 24000Hz。

##### `TTSContext::synthesize(text)` — 语音合成

1. 校验 TTS 实例已加载、文本非空
2. 调用 `SherpaOnnxOfflineTtsGenerate`，参数：
   - `sid = 26`：说话人 ID（Kokoro 多音色模型中的第 26 号声音）
   - `speed = 1.0f`：语速（1.0 为正常速度）
3. 将生成的音频数据（`audio->samples`，float 数组）拷贝到 `std::vector<float>`
4. 释放底层音频结构体（`SherpaOnnxDestroyOfflineTtsGeneratedAudio`）
5. 返回音频数据

> 合成是**同步阻塞**操作，耗时与文本长度正相关。

---

## 三、主程序详解（main.cpp）

### 3.1 运行模式

程序支持两种运行模式，通过命令行参数选择：

| 模式 | 命令行参数 | 触发方式 | 说明 |
|------|-----------|----------|------|
| VAD 模式 | `--vad`（默认） | 自动语音检测 | 麦克风持续录音，VAD 自动检测语音起止 |
| 手动模式 | `--manual` | 按住空格录音 | 按住空格键录音，松开结束 |

### 3.2 状态机

主程序的核心是一个五状态有限状态机：

```
┌─────────────────────────────────────────────────────────────────┐
│                                                                 │
│   ┌───────┐  空格/VAD确认  ┌───────────┐  空格松开/VAD端点  ┌────────────┐
│   │ IDLE  │──────────────→│ RECORDING │──────────────────→│ RECOGNIZING│
│   │ 等待   │              │ 录音中     │                    │ 语音识别    │
│   └──┬───┘              └───────────┘                    └─────┬──────┘
│      ↑                                                        │
│      │                   ┌────────────┐    识别结果有效        │
│      │                   │  PLAYBACK  │←───────────────────────┤
│      │                   │ 播放TTS    │                        │
│      │                   └────────────┘                        ↓
│      │                        ↑ 播放完毕              ┌────────────┐
│      └────────────────────────┤                       │ GENERATING │
│             用户打断播放       └───────────────────────│ LLM生成    │
│                                                           └────────────┘
└─────────────────────────────────────────────────────────────────┘
```

| 状态 | 职责 | 退出条件 |
|------|------|----------|
| `IDLE` | 等待用户输入 | 手动模式：空格按下；VAD模式：检测到确认语音 |
| `RECORDING` | 录音采集 | 手动模式：空格松开；VAD模式：检测到端点 |
| `RECOGNIZING` | ASR 语音识别 | 识别完成（自动） |
| `GENERATING` | LLM 生成 + TTS 流式合成 | 生成完成（自动） |
| `PLAYBACK` | 等待 TTS 音频播完 | 缓冲区播空 或 用户按空格打断 |

### 3.3 辅助函数

##### `pollVAD(audio_dev, vad, out_buffer)` — VAD 轮询

封装了"从环形缓冲区取数据 → 累积到输出缓冲区 → 逐帧送入 VAD"的完整流程：

1. 调用 `audio_dev.fetchRecordedData()` 从环形缓冲区取出当前可用数据
2. 如果数据为空，直接返回当前 VAD 状态
3. 将数据追加到 `out_buffer`（累积完整录音）
4. 按 VAD 帧长切分数据，逐帧调用 `vad.processFrame`
5. 返回当前 VAD 状态

> 注意：`pollVAD` 只处理对齐的帧，末尾不足一帧的残余数据会被丢弃。这在实际使用中影响极小（最多丢失 30ms 音频）。

### 3.4 主循环详解

#### 初始化阶段

1. 解析命令行参数，确定运行模式
2. 创建 `AudioDevice` 实例（初始化音频硬件）
3. 如果是 VAD 模式，初始化 VAD 并调整参数：
   - 语音确认时长：300ms → **100ms**（更快触发，只要稍微发出声音就开始录音）
   - 静音超时时长：800ms → **1200ms**（更宽容，说话停顿不会过早切断）
4. 加载 ASR 模型（Whisper small q5_1 量化版）
5. 加载 LLM 模型（Qwen3-8B Q5_K_M 量化版）
6. 加载 TTS 模型（Kokoro 多语言 v1.1）

#### IDLE 状态

**手动模式：**
- 检测空格按下 → 如果正在播放则先停止播放 → 启动录音 → 切入 RECORDING

**VAD 模式：**
- 首次进入时启动录音设备、重置 VAD、清空缓冲区
- 持续调用 `pollVAD` 检测语音
- 检测到 CONFIRMED 状态 → 切入 RECORDING
- 空格键仍可作为 fallback 触发录音

#### RECORDING 状态

**手动模式：**
- 检测空格松开 → 取出所有录音数据 → 停止录音 → 裁剪静音
- 如果裁剪后数据为空，回到 IDLE；否则切入 RECOGNIZING

**VAD 模式：**
- 持续调用 `pollVAD` 采集数据并检测端点
- 检测到 ENDPOINT → 取出剩余数据 → 停止录音 → 裁剪静音
- 空格松开仍可作为 fallback 结束录音

#### RECOGNIZING 状态

两种模式共用：
1. 调用 `asr.transcribe(audio_buffer)` 执行语音识别
2. 打印识别结果
3. 如果识别结果为空或长度 < 3 字符，视为无效输入，回到 IDLE
4. 否则切入 GENERATING

> 长度 < 3 的过滤是为了避免将呼吸声、咳嗽声等噪声误识别为有效输入。

#### GENERATING 状态

两种模式共用，这是最复杂的状态，实现了**流式 TTS**（边生成边合成边播放）：

1. 启动播放设备
2. 调用 `llm.generate_response`，传入回调函数处理每个生成的 token：
   - **检测 `<think` 标签**：进入思考过程，标记 `is_thinking = true`，灰色输出
   - **检测 `</think` 标签**：退出思考过程，标记 `is_thinking = false`
   - **思考过程中**：只打印 token，不送入 TTS
   - **正常输出中**：累积 token 到 `sentence_buffer`，检测到句子结束标点（`。！？.!?` 或换行）时：
     - 检查句子是否包含有效字符（排除纯空白）
     - 调用 `tts.synthesize` 合成该句
     - 调用 `audio_dev.queueAudio` 送入播放缓冲区
     - 清空 `sentence_buffer`
3. LLM 生成完毕后，处理 `sentence_buffer` 中的残余文本（扫尾）
4. 切入 PLAYBACK 状态

> **流式 TTS 的核心优势**：不需要等 LLM 生成完整回复再合成，而是每凑够一个句子就立即合成播放，大幅降低用户感知的响应延迟。

#### PLAYBACK 状态

1. 检查播放缓冲区是否为空（`isPlayBufferEmpty`）
2. 缓冲区播空 → 停止播放设备 → 切回 IDLE
3. 用户按空格 → 打断播放 → 切回 IDLE（允许用户在 AI 说话时插嘴）

#### 主循环节奏

每次循环末尾休眠 10ms（`sleep_for(10ms)`），避免空转占用 CPU。这意味着状态机的轮询频率约为 100Hz，对于语音交互场景完全足够。

---

## 四、关键设计决策与注意事项

### 4.1 线程模型

```
┌──────────────────┐     ┌──────────────────┐     ┌──────────────────┐
│  miniaudio 录音线程 │     │   主线程（状态机）  │     │  miniaudio 播放线程 │
│                  │     │                  │     │                  │
│ captureCallback  │     │ pollVAD          │     │ playCallback     │
│   → 写入录音RB    │────→│   → 读取录音RB    │     │   → 读取播放RB    │
│                  │     │ queueAudio       │────→│                  │
│                  │     │   → 写入播放RB    │     │                  │
└──────────────────┘     └──────────────────┘     └──────────────────┘
       线程安全由 miniaudio PCM Ring Buffer 保证
```

- 录音线程和播放线程由 miniaudio 内部管理
- 主线程通过环形缓冲区与音频线程交互，天然线程安全
- LLM 推理和 TTS 合成在主线程中执行（阻塞式），不会与音频回调并发

### 4.2 延迟优化策略

| 策略 | 实现位置 | 效果 |
|------|----------|------|
| 流式 TTS | main.cpp GENERATING | 边生成边播放，无需等完整回复 |
| VAD 端点检测 | VAD.cpp | 自动判断说话结束，无需手动操作 |
| Whisper 贪心解码 | ASR.cpp | 比 beam search 更快 |
| llama.cpp 量化模型 | LLM.cpp | Q5 量化在精度和速度间取得平衡 |
| KV Cache 复用 | LLM.cpp | 后续对话无需重复编码历史 |

### 4.3 切换模型时的注意事项

1. **切换 TTS 模型**（如从 Kokoro 换成 vits）：
   - 修改 `TTSContext::load_model` 中的配置代码
   - **必须同步修改** `AudioFormat::play_rate`（vits = 44100，Kokoro = 24000）
   
2. **切换 LLM 模型**：
   - 修改 `main.cpp` 中的模型路径
   - 如果新模型不支持 ChatML 格式，需要修改 `generate_response` 中的 prompt 模板
   - 如果新模型不支持 `<think/>` 标签，需要移除相关逻辑

3. **切换 ASR 模型**：
   - 修改 `main.cpp` 中的模型路径
   - whisper.cpp 的 API 不变，但不同大小的模型精度和速度不同

### 4.4 已知的小问题与改进空间

1. **`LLMContext::token_to_str` 缓冲区**：使用 128 字节栈缓冲区，对于绝大多数 token 足够，但极少数特殊 token 可能超出。可改用动态分配。

2. **`AudioDevice::queueAudio` 忙等待**：缓冲区满时用 10ms 休眠轮询，可改用条件变量通知机制。

3. **句子分割策略**：当前用标点符号（`。！？.!?`）分割，对英文缩写（如 "Dr."）可能误分割。可引入更智能的分割逻辑。

4. **VAD 残余帧丢失**：`pollVAD` 中不足一帧的尾部数据被丢弃，最多丢失 30ms 音频，实际影响极小。

5. **TTS 参数硬编码**：说话人 ID（26）和语速（1.0）硬编码在 `synthesize` 中，可改为可配置参数。

---

## 五、快速上手指南

### 5.1 编译依赖

- miniaudio（单头文件，已包含在项目中）
- whisper.cpp
- llama.cpp
- sherpa-onnx
- WebRTC VAD（头文件 + 源码）

### 5.2 模型文件准备

```
models/
├── ggml-small-q5_1.bin          # Whisper ASR 模型
├── Qwen3-8B-Q5_K_M.gguf        # Qwen LLM 模型
└── kokoro-multi-lang-v1_1/      # Kokoro TTS 模型目录
    ├── model.onnx
    ├── voices.bin
    ├── tokens.txt
    ├── lexicon-zh.txt
    ├── lexicon-us-en.txt
    ├── espeak-ng-data/
    ├── dict/
    └── date-zh.fst
```

### 5.3 运行

```bash
# VAD 自动模式（默认）
./voice_bot

# 手动键盘模式
./voice_bot --manual

# 查看帮助
./voice_bot --help
```

### 5.4 操作说明

| 模式 | 开始录音 | 结束录音 | 打断播放 | 退出 |
|------|----------|----------|----------|------|
| VAD | 自动检测 | 自动检测 | 空格键 | ESC |
| 手动 | 按住空格 | 松开空格 | 空格键 | ESC |
