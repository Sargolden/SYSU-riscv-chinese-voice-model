# SYSU RISC-V 中文语音模型项目 · 入门开发者解析文档

> 面向读者：只具备最基础 C++ 知识的学生。
> 阅读方法：先读第 1、2 章建立全局观与背景知识，再按需深入第 3 章（代码）、第 4 章（优化）、第 5、6 章（编译与部署）。
> 本文所有事实均来自仓库源码与文档（会标注文件与行号）；存在疑点处会明确标出，不做猜测。

---

## 第 1 章 概述

### 1.1 这个项目是什么

本项目是中山大学集成电路学院的大创项目，目标是**在一块 RISC-V 架构的开发板上，部署一套完全离线运行的中文语音助手**：你对板子说话，板子"听懂"（语音识别），用大语言模型"思考"并生成回答，再把回答"说出来"（语音合成），全程不联网。

**为什么要做这件事？** 通常语音助手依赖云端服务器（把录音上传、服务器算完再传回）。离线端侧方案有三个价值：

1. **隐私**：语音数据不出设备；
2. **离线可用**：无网络环境也能工作；
3. **延迟可控**：不受网络波动影响——但代价是所有计算都要在一块性能有限的开发板 CPU 上完成，因此本项目的大部分技术工作都围绕"如何在弱算力上把延迟压到可用水平"展开。

### 1.2 目标硬件

开发板为 **MilkV Jupiter M1**，核心是一颗 **SpacemiT（进迭时空）X60 芯片**：

- 8 个 RISC-V 64 位 CPU 核，主频 1.6 GHz；
- 8 核分为 **2 个簇（cluster），每簇 4 核，每簇独享 1MB L2 缓存**——这个拓扑结构对性能调优影响很大（见 2.1 与 4.5 节）；
- 16GB 内存，运行 BianbuOS 2.0（一种 Linux 发行版）；
- CPU 支持 **RVV 1.0 向量扩展**与 **SpacemiT IME 矩阵加速单元**（见 2.1 节），这是"不用 GPU 也能跑大模型"的关键。

作为对比：x86 PC 只用作开发机（写代码、交叉编译），项目通过 `boards/` 目录的板级配置文件也可移植到其他 RISC-V 板卡。

### 1.3 整体流水线与状态机

一次完整对话的数据流：

```mermaid
flowchart LR
    A[麦克风<br/>miniaudio 16kHz] --> B[Silero VAD<br/>检测说话起止]
    B --> C[ASR 语音识别<br/>SenseVoice int8]
    C --> D[LLM 大模型<br/>Qwen3-1.7B / llama.cpp]
    D -->|逐句流式输出| E[TTS 语音合成<br/>VITS 流水线]
    E --> F[扬声器播放<br/>miniaudio 8kHz]
    E -->|副本作为参考信号| G[SpeexDSP AEC<br/>回声消除]
    A --> G
    G -->|消除回声后| H[VAD 打断检测]
    H -->|用户开口即打断播放| B
```

程序主循环是一个四态**状态机**（state machine，即"任何时刻只处于若干明确状态之一、按条件跳转"的控制结构），定义在 `src/main.cpp:25-30`：

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> GENERATING: VAD 检测到一段完整语音<br/>且识别出有效文本
    IDLE --> RECORDING: 手动模式按下空格
    RECORDING --> GENERATING: 松开空格且识别有效
    RECORDING --> IDLE: 识别无效（误触发）
    GENERATING --> PLAYBACK: LLM 生成完毕<br/>TTS 排队合成中
    PLAYBACK --> IDLE: 播放完毕 / 用户开口打断 / 超时
```

- **IDLE（空闲）**：录音常开，VAD 持续检测是否有人说话；
- **RECORDING（录音）**：仅手动模式使用（按住空格说话）；
- **GENERATING（生成）**：LLM 流式生成文字，凑成一句就立刻推给 TTS 线程合成——两条流水线并行，是压低首响延迟的关键；
- **PLAYBACK（播放）**：边播放边做回声消除 + VAD 检测，用户一开口就打断播放、回到 IDLE。

### 1.4 技术选型一览

| 环节 | 选型 | 说明 |
|---|---|---|
| 音频采集/播放 | miniaudio + ALSA | 单头文件 C 库，直接驱动 Linux ALSA 声卡 |
| VAD 语音端点检测 | Silero VAD（经 sherpa-onnx） | 判断"哪段音频是人在说话" |
| ASR 语音识别 | SenseVoice int8（sherpa-onnx，ONNX 模型） | 离线批式识别，支持中英日韩粤 |
| LLM 大语言模型 | Qwen3-1.7B（Q4_0 量化，llama.cpp 推理） | 板上 decode 约 3.9 token/s |
| TTS 语音合成 | icefall VITS zh-aishell3（sherpa-onnx，ONNX 模型） | 中文多说话人合成 |
| AEC 回声消除 | SpeexDSP（MDF 算法） | 支撑"打断"功能的基础 |
| 硬件加速 | GGML RVV 向量化 + SpacemiT IME1 + SpacemiT ORT | RISC-V 平台专属 |

以上名词都会在第 2 章逐一解释。

### 1.5 实测性能（RISC-V 板上）

数据引自 `docs/architecture.md`：

- 首响延迟（说完话到第一声回答）：约 **6 秒**（优化前为 10–30 秒）；
- LLM decode（逐字生成）约 **3.9 token/s**；
- ASR 的 RTF（实时率，见 2.2.7）为 **0.25**，即识别 1 秒语音耗时 0.25 秒；
- TTS 合成 20 字句子约 1–2 秒。

---

## 第 2 章 硬件与人工智能基础知识

本章解释后文需要的全部背景知识。每个术语首次出现处即给出定义。

### 2.1 硬件基础

#### 2.1.1 RISC-V 与指令集架构（ISA）

**指令集架构（ISA, Instruction Set Architecture）**是 CPU 能执行的全部机器指令的规范。x86（Intel/AMD）和 ARM 是封闭或需授权的 ISA；**RISC-V 是开源免费的 ISA**，任何人都可以设计兼容的 CPU。本项目选择 RISC-V 的意义正在于验证国产开源 ISA 生态能否承载真实的 AI 应用。

ISA 采用"基础集 + 扩展"的命名方式。本项目用到的扩展：

- `rv64gc`：64 位基础整数集 + 常用扩展（M 乘除、A 原子、F 单精度浮点、D 双精度浮点、C 压缩指令）；
- **RVV 1.0（`v`，RISC-V Vector）**：向量扩展。标量指令一次处理一个数，向量指令一条指令同时处理一整"车道"（一批）数据。AI 推理本质上是海量矩阵乘加，向量化是最重要的加速手段之一；
- `zvfh` / `zfh`：半精度浮点（16 位浮点数，FP16）的向量/标量支持。AI 模型常用 FP16 或更低精度以节省内存与带宽；
- `zicbop`：缓存块预取指令，可提前把要用的数据"拉"进缓存；
- `zihintpause`：自旋等待时的"让核"提示，降低功耗与总线争抢。

#### 2.1.2 SpacemiT IME 矩阵单元（`xsmtvdotii`）

X60 的每个 CPU 核内还有一个**私有的矩阵加速单元 IME（Intelligence Matrix Engine）**，配套自定义指令扩展 `xsmtvdotii`，可执行 int8×int4 的向量点积运算（`vmadot` 指令）——这正是量化后神经网络最核心的运算。它相当于在通用 CPU 里嵌入了一小块"AI 专用电路"，让 1.6GHz 的 CPU 也能跑出可用的大模型速度。

验证 IME 是否真正生效的方法很硬核：用 `objdump` 反汇编编译产物，统计 `vmadot` 指令出现次数（项目实测有 160 条）。

#### 2.1.3 双簇拓扑与缓存：为什么"绑核"是性能旋钮

**缓存（cache）**是 CPU 核旁的高速小容量存储，访问内存（RAM）比访问缓存慢几十倍。X60 的 8 核分 2 簇，**每簇 4 核共享 1MB L2 缓存，簇间不共享**。

由此产生的工程结论（项目实测，`include/ThreadAffinity.hpp` 头注释）：

- 一个多线程任务若被调度器随意打散到两簇，线程间共享的数据就要跨簇传输，性能大降（LLM decode 实测慢 2.5 倍）；
- 但 LLM 的 prefill 阶段（见 2.2.4）能并行吃满 8 核，强行绑在单簇反而慢 3.5 倍；
- 所以最终策略：**LLM 不绑核（让调度器用满 8 核），TTS 绑在 4–7 核（第二簇）与 LLM 隔离**。

这个知识点称为**线程亲和性（thread affinity）**：用系统调用（Linux 下 `pthread_setaffinity_np`）把一个线程"钉"在指定 CPU 核上运行。

#### 2.1.4 交叉编译（cross-compilation）

开发板性能弱、存储小，不适合在板上编译大型 C++ 工程。**交叉编译**指在 x86 开发机上用专门的交叉编译器（如 `riscv64-unknown-linux-gnu-g++`）生成 RISC-V 机器码，再把产物拷贝到板上运行。配套概念：

- **工具链（toolchain）**：交叉编译器 + 链接器 + 二进制工具（ar/strip 等）的集合，本项目位于 `/opt/spacemit`；
- **sysroot**：目标系统（开发板）的头文件与库的副本，交叉编译时从这里找依赖；
- `-march` / `-mabi`：编译选项，告诉编译器目标 CPU 支持哪些 ISA 扩展、使用哪种函数调用约定（`lp64d` 表示 64 位、双精度浮点走硬件寄存器）。

### 2.2 人工智能基础

#### 2.2.1 神经网络推理与 ONNX / ONNX Runtime

训练好的神经网络模型需要一种通用格式保存。**ONNX（Open Neural Network Exchange）**是跨框架的模型交换格式（`.onnx` 文件）；**ONNX Runtime（ORT）**是微软主导的推理引擎（inference engine，即"加载模型并执行计算"的软件），用 C++ 写成，跨平台。

ORT 的**执行提供器（EP, Execution Provider）**是后端插件机制：同一个 ONNX 模型，可以把计算派发给 CPU、GPU 或厂商加速器。SpacemiT 为 X60 发布了专用 EP（`libspacemit_ep.so`），内部用 RVV+IME 加速 ONNX 算子。本项目 ASR/VAD/TTS 三个 ONNX 模型的 provider 均可配置为 `cpu` 或 `spacemit`（实测后仅 VAD 留在 spacemit，原因见 4.2 节）。

#### 2.2.2 ASR：自动语音识别

**ASR（Automatic Speech Recognition）**把语音波形转成文字。本项目默认模型 **SenseVoice**（通义实验室开源的多语言模型，229MB int8 量化版），特点：- **离线批式（offline）**：等一整段话说完再一次性识别，准确率高但无法边说边出字；
- **ITN（Inverse Text Normalization，逆文本规范化）**：把"一百"转成"100"这类书面化处理，配置中 `use_itn=1` 开启。

仓库里还保留了流式识别（streaming，边说边出字）的实现 `StreamingASR`（`src/ASR.cpp`），以及 whisper.cpp 备用路径，但**当前主链路均未使用**，属于历史演进留下的代码（见 3.5 节）。

#### 2.2.3 TTS：语音合成与 VITS

**TTS（Text-To-Speech）**把文字转成语音波形。本项目使用 **VITS**（一种端到端神经网络声码器架构）的 icefall 中文模型（aishell3 数据集训练，支持多说话人）。配套文件：

- `model.onnx`：声学模型本体；
- `lexicon.txt`：词典（汉字→拼音音素）；
- `rule.far` / `rule.fst`：**文本正则化（Text Normalization）规则**，把"2026年"展开成"二零二六年"这类可发音文本，采用 FST（有限状态转换器，一种处理字符串变换的经典自动机结构）实现。

#### 2.2.4 LLM：大语言模型核心概念

**LLM（Large Language Model）**逐 token 生成文本。**token** 是文本的最小处理单元（一个汉字、一个英文单词片段等），由 tokenizer（分词器）完成"文本 ↔ token id"的转换。生成过程分两阶段：

- **prefill（预填充）**：把你的全部输入一次性算完，计算密集、可多核并行；
- **decode（解码）**：逐个生成输出 token，每步只算一个新 token，瓶颈在**内存带宽**（每步都要把全部权重读一遍），难并行。

**量化（quantization）**：把模型权重从 FP16/FP32（每参数 2–4 字节）压缩到 int8/int4（1 字节/半字节），内存与带宽占用成倍下降，精度损失有限。本项目 LLM 用 **Q4_0**（4 位量化，约 1GB），格式为 **GGUF**（llama.cpp 的模型文件格式）；KV Cache 用 **Q8_0**（8 位）。

**KV Cache**：Transformer 模型生成每个 token 时要"回顾"前面所有 token 的中间结果（Key/Value 矩阵）。缓存它们（KV Cache）可避免重复计算，但会随对话轮数增长而占满内存——所以需要**滑动窗口驱逐**策略（见 3.6 节）。

**采样（sampling）**：模型每步输出的是词表上每个 token 的概率分布（logits），"采样"决定选哪个：

- **temperature（温度）**：压低温度让输出更确定（本项目 0.2）；
- **top_k**：只从概率最高的 k 个候选里选（本项目 40）；
- **top_p（核采样）**：只从累计概率达 p 的最小候选集里选（本项目 0.9）；
- **penalties（惩罚）**：对重复出现的 token 降权，防止复读。

采样器的**执行顺序**对性能影响巨大，这是本项目最著名的优化案例（见 4.3 节）。

**Chat 模板与非思考模式**：Qwen3 系列支持"思考模式"（先输出 `<think>...</think>` 推理过程再回答），对语音助手纯属浪费。项目通过 chat 模板参数 `enable_thinking=false` 加预填空思考块的方式关闭它（见 4.3 节）。

**ChatML 格式**：Qwen 系列的对话格式约定，用 `<|im_start|>role ... <|im_end|>` 包裹每轮对话。

#### 2.2.5 VAD：语音活动检测

**VAD（Voice Activity Detection）**判断一段音频中"哪些时刻有人在说话"。本项目用 **Silero VAD**（轻量神经网络模型，仅 629KB），输出每帧语音概率，配合阈值（0.5）、最短静音时长（0.3s）、最短语音时长（0.1s）等参数切出完整语音段。它在项目里身兼两职：IDLE 状态检测用户开口、PLAYBACK 状态检测用户打断。

#### 2.2.6 AEC：声学回声消除——打断功能的前置条件

**场景问题**：播放 TTS 回答时，麦克风会收录到扬声器自己的声音。如果此时直接做 VAD，会把"板子自己说话"误判成"用户在说话"，导致误打断。

**AEC（Acoustic Echo Cancellation，声学回声消除）**的做法：把即将播放的信号（**远端参考，far-end reference**）与麦克风信号（**近端，near-end**）同时送入自适应滤波器，估计出回声成分并从近端信号中减去，剩下的就是"真实用户声音"。本项目用 SpeexDSP 库的 MDF 算法（128ms 回声尾长、30ms 帧）。

#### 2.2.7 性能度量：RTF 与 tok/s

- **RTF（Real-Time Factor，实时率）**= 处理耗时 ÷ 音频时长。RTF < 1 表示快于实时，越小越好；
- **tok/s**：LLM 每秒生成的 token 数；其倒数 ms/token 表示单 token 耗时；
- **首响延迟（TTFT 类指标）**：用户说完话到听到第一声回答的时间，是语音助手体验的核心指标，本项目的多项优化都服务于它。

---

## 第 3 章 各模块代码详解

本章按"音频输入 → 输出"的数据流顺序讲解每个模块。每节先说**为什么需要它**，再讲**怎么做**。

源码布局：

```
include/  头文件（类声明 + 接口文档）
src/      实现文件
```

### 3.1 main.cpp —— 主控与状态机（约 906 行）

**为什么需要一个"主控"**：各模块（录音、识别、生成、合成、播放）彼此独立运行在不同的线程里，必须有一个总调度者决定"现在处于对话的哪个阶段、数据该流向谁"。main.cpp 就是这个调度者。

#### 3.1.1 启动流程（`src/main.cpp:139` 起）

```cpp
// 1. 设定代码内默认值（模型路径、线程数、采样率……）
// 2. 加载 INI 配置文件覆盖默认值（config/default.ini）
// 3. 解析命令行参数（CLI）再次覆盖 —— 优先级：默认值 < INI < CLI
// 4. 若带 --test-llm / --test-asr / --test-tts，走自测分支后退出
// 5. 否则初始化主链路各模块，进入主循环
```

三级配置的好处：开发机与开发板可以用同一份二进制，仅换 ini 文件即可切换模型路径、线程数、声卡设备名等（`boards/` 目录为不同板卡预制了 ini）。

初始化顺序（`main.cpp:427-484`）有讲究：

1. `AudioDevice`（构造即启动录音/播放设备）；
2. `SileroVAD`（阈值 0.5、最短静音 0.3s、检测窗口 512 样本）；
3. `AecProcessor` + `FarEndRefBuffer`（打断功能的基石）；
4. `OfflineASR`（加载 SenseVoice 模型）；
5. `LLM`（加载 Qwen3 GGUF，约 1GB，耗时数秒）；
6. `TTSPipeline`——注意 `main.cpp:479` 用 `ScopedAffinity` 把初始化包起来，让 TTS 内部的线程池"继承"绑核设置（原理见 3.8.2）。

#### 3.1.2 优雅退出

```cpp
volatile sig_atomic_t g_user_stop = false;   // main.cpp:22
```

按 Ctrl+C 时操作系统会发 SIGINT 信号，信号处理函数里**只允许做极简操作**（此处仅置标志位），主循环每轮检查该标志后自行清理资源退出。这是 C/C++ 信号处理的规范做法：在信号处理器里调用 malloc/printf 等复杂函数是未定义行为。

#### 3.1.3 主循环与四个状态（`main.cpp:526-898`）

主循环每 10ms 执行一轮（`main.cpp:897` 的 sleep），按当前状态分发处理：

**IDLE（`main.cpp:535-612`）**——VAD 模式下录音常开：

- 维护一个 1 秒的 **预滚（pre-roll）环形缓冲**（`main.cpp:563-567`）。**为什么**：VAD 判定"语音开始"必然滞后于真实开口时刻，若无预滚，每句话开头的几十毫秒会被切掉（俗称"吞字"）。取出语音段时把 0.5s 预滚拼在前面再送 ASR（`main.cpp:584-592`）。
- 识别结果经 `isValidQuery()`（`main.cpp:55`，长度 < 3 码点视为误识别）过滤，有效则进入 GENERATING。

**GENERATING（`main.cpp:660-773`）**——LLM 在独立线程 `llm_worker` 中运行，主线程轮询进度、接收回调：

- **分句策略**（`main.cpp:695-725`）是压低首响延迟的核心，逻辑为：
  - 遇到强标点（`。！？` 等）立即切句；
  - 遇到逗号且已累计 ≥2 个码点也切（防止切出"我，"这种碎句）；
  - 首句满 `tts_first_len`（默认 8）个码点仍无标点则强制切——因为第一句越早交给 TTS，用户越早听到声音；
  - `utf8Len()`（`main.cpp:60`）按 UTF-8 前导字节统计码点数而非字节数（一个汉字占 3 字节但算 1 码点）。

**PLAYBACK（`main.cpp:778-883`）**——全双工打断检测：

- 每 480 个样本（30ms）为一帧：从 `far_end_ref` 取远端参考 → `aec.processFrame` 消回声 → 喂给 VAD；
- **连续 6 帧（约 180ms）**检测到语音才确认打断（`BARGE_CONFIRM_FRAMES`，`main.cpp:809-826`）——单帧可能是噪声尖峰，连续确认可防止误触发；
- 打断后：停 TTS、清播放缓冲、复位 AEC，回 IDLE；
- 播放缓冲空超过 150ms 视为播放完毕回 IDLE；另有 30s 硬超时兜底（`main.cpp:860`），防止异常情况下卡死在播放态。

#### 3.1.4 值得注意的实现细节（含小瑕疵）

- 各状态使用若干 `static` 局部变量（如 `main.cpp:620` 的 `audio_buffer`）在多次循环间保持数据——能工作（主循环是单线程的），但不优雅，重入语义依赖隐含约定；
- `main.cpp:316-318` 的 `llm.setMaxPredict` 被重复调用了两次（无害，属遗留）；
- PLAYBACK 状态只处理完整的 480 样本帧，尾部不足一帧的样本被丢弃（影响可忽略）。

### 3.2 AudioDevice —— 音频设备封装（miniaudio）

**文件**：`include/AudioDevice_v2.1.hpp`、`src/AudioDevice_v2.1.cpp`
**为什么**：直接操作 Linux ALSA 声卡 API 繁琐且易错，miniaudio 是一个单头文件的成熟 C 库，封装了跨平台音频采集/播放。本模块再把 miniaudio 封装成项目需要的接口。

**关键设计**：

1. **采样率策略**（`AudioDevice_v2.1.hpp:21-30`）：录音直接采 16kHz——与 VAD/ASR/AEC 要求的采样率一致，**全程零重采样**；播放默认 8kHz（电话音质，可配），是板上实测的优化取值（降低播放与 AEC 负载），并非 bug。
2. **环形缓冲区（ring buffer）**：一块首尾相接的固定内存（65536 帧，16kHz 下约 4 秒），写指针追上读指针则覆盖/等待，是音频实时系统的标准结构。构造时由用户态预分配内存再交给 `ma_pcm_rb_init`（`AudioDevice_v2.1.cpp:26-38`），避免 miniaudio 内部分配带来的不确定性。
3. **回调线程**：miniaudio 内部为采集和播放各起一个线程，回调函数里用 acquire/commit 协议**直接读写环形缓冲、零中间拷贝**（`AudioDevice_v2.1.cpp:106-152`）；回调线程被命名为 `ma_capture`/`ma_play`，便于用 top/监控脚本观察。
4. **背压（backpressure）**：`queueAudio()`（`AudioDevice_v2.1.cpp:283-309`）把 TTS 合成的单声道音频逐样本复制成立体声写入环缓；写满时 sleep 10ms 等待——这样 TTS 合成比播放快时会自然减速，内存不会无限增长。
5. **键盘输入**：`processInput()`（`AudioDevice_v2.1.cpp:262-281`）用 termios 把终端设为非阻塞模式，600ms 消抖窗口模拟"按住/松开空格"（手动模式用）。

### 3.3 SileroVAD —— 语音端点检测

**文件**：`include/SileroVAD.hpp`、`src/SileroVAD.cpp`
**职责**：薄封装 sherpa-onnx 提供的 Silero VAD C API。

- `init()`（`SileroVAD.cpp:15-51`）：阈值 0.5、最短静音 0.3s、最短语音 0.1s、最长语音 20s、窗口 512 样本、内部缓冲 30s；
- 接口极简：`acceptWaveform`（喂音频）、`isEmpty`（是否有完整语音段可取）、`front`/`pop`（取段）、`reset`（切换状态时清空）；
- `acceptWaveform` 用 try/catch 包裹（`SileroVAD.cpp:53-61`）——**为什么**：SpacemiT EP 抛出的 C++ 异常会穿过 sherpa-onnx 的 C API 边界，不接住会直接 terminate 整个进程（这是 4.2 节"EP 异常防护"的一部分）。

### 3.4 AecProcessor + FarEndRefBuffer —— 回声消除双子模块

**为什么拆成两个**：AEC 算法（SpeexDSP）要求近端（麦克风）与远端（扬声器）信号**同采样率、同帧长、时间上对齐**。麦克风是 16kHz，而 TTS 输出是播放采样率（8k 或更高），且由另一个线程产生——所以需要一个缓冲模块负责"重采样 + 跨线程暂存 + 对齐取帧"，这就是 FarEndRefBuffer。

**AecProcessor**（`src/AecProcessor.cpp`）：

- `init()`（:16-40）：`speex_echo_state_init(帧长480, 滤波器长2048)`——2048 = 16kHz × 128ms，即"回声尾长"，表示扬声器声音经房间反射最多延迟 128ms 仍能消除；预分配三个 int16 工作缓冲，避免每帧分配内存；
- `processFrame()`（:42-58）：SpeexDSP 只接受 int16 格式，故每帧做 float32→int16→（消回声）→float32 的转换；
- `reset()`：每轮对话/打断后清空滤波器状态，重新开始自适应。

**FarEndRefBuffer**（`src/FarEndRefBuffer.cpp`）：

- `push()`（:10-23，TTS 线程调用）：用**线性插值**把 TTS 音频重采样到 16kHz（简单但够用的重采样算法），加锁追加进缓冲；超过 4 秒则丢弃最旧数据（防止异常情况内存膨胀）；
- `fetchFrames()`（:25-36，主线程 PLAYBACK 循环调用）：取走一帧即 erase；不足一帧填零并返回 false；
- 用 `std::mutex` 保护跨线程访问，构造时 `reserve` 预分配 4 秒容量。

### 3.5 ASR —— 语音识别

**文件**：`include/ASR.hpp`、`src/ASR.cpp`
**历史背景（帮助理解为什么有两套代码）**：项目早期用 whisper.cpp 做识别（代码已删，仅 `ASR.hpp:32` 留有注释），后换成 sherpa-onnx 的流式 zipformer（`StreamingASR`），最终定型为 SenseVoice 离线批式识别（`OfflineASR`）。`StreamingASR` 代码保留但主链路未用。

**OfflineASR（当前主用，`ASR.cpp:240-300`）**：

```cpp
bool load_model(model_dir, num_threads, provider);   // ASR.cpp:249
std::string transcribe(const float* samples, int n); // ASR.cpp:284
```

- `load_model`：固定加载目录下的 `model.int8.onnx` + `tokens.txt`，配置 `language="zh"`、`use_itn=1`，provider 可切 cpu/spacemit；
- `transcribe`：每次调用新建一个识别流（OfflineStream）→ 喂入整段 16kHz 波形 → 解码 → 取结果销毁。无内部线程、无跨调用状态，非常简单的"函数式"接口。

**StreamingASR（保留未用，`ASR.cpp:31-234`）**值得一看的两个设计：

- `load_model`（:48-129）能**自动探测模型类型**：按文件名组合寻找 encoder/decoder/joiner（int8 优先回退 fp32），有 joiner 文件即 transducer 架构，还通过在 encoder 二进制中搜索字符串区分 zipformer2/zipformer 以选择不同解码参数；
- accept/decode 分离：IDLE 阶段只缓冲不解码（省 CPU），RECORDING 阶段才逐块解码实时出字。

### 3.6 LLM —— llama.cpp 封装（全项目优化最密集的模块）

**文件**：`include/LLM.hpp`、`src/LLM.cpp`
**职责**：加载 GGUF 模型、管理多轮对话的 KV Cache、流式生成、支持随时打断。

#### 3.6.1 关键成员（`LLM.hpp:58-86`）

```cpp
llama_model*   model;      // 模型权重（只读，可多 context 共享）
llama_context* ctx;        // 推理上下文（含 KV Cache，有状态）
llama_sampler* sampler;    // 采样链
int n_past;                // KV Cache 已占用的 token 数
int max_context = 2048;    // 上下文总容量
std::vector<llama_token> sys_tokens_;  // System Prompt 的 token（钉在 KV 头部）
std::atomic<bool> stop_requested_;     // 打断标志（可跨线程安全读写）
```

#### 3.6.2 采样链初始化（`LLM.cpp:41-62`）——顺序即性能

```cpp
llama_sampler_chain_add(sampler, llama_sampler_init_temp(0.2f));
llama_sampler_chain_add(sampler, llama_sampler_init_top_k(40));   // 必须先于 top_p
llama_sampler_chain_add(sampler, llama_sampler_init_top_p(0.9f, 1));
llama_sampler_chain_add(sampler, llama_sampler_init_penalties(128, 1.25f, ...));
llama_sampler_chain_add(sampler, llama_sampler_init_dist(seed));
```

**为什么 top_k 必须在 top_p 之前**：Qwen3 词表约 15 万 token。若 top_p 先执行，它要对全部 15 万个概率值做 softmax 和排序，在 X60 上每 token 耗时上百毫秒；先用 top_k 截到 40 个候选后，top_p 的开销可忽略。仅此一处顺序调整，采样耗时就从 220ms/token 降到 6ms/token（详见 4.3 节）。

#### 3.6.3 模型加载（`LLM.cpp:71-126`）

- `n_ctx=2048`；**KV Cache 量化为 Q8_0**（`type_k/type_v`）；**开启 Flash Attention**（一种重排注意力计算顺序以降低内存访问的算法）；
- 探测 `<think>`/`</think>` 是否各为单个 token，若是则准备"非思考预填块"（`"<think>\n\n</think>\n\n"`），后续每轮对话预填它使模型跳过思考（见 4.3 节）；
- 记录 `<|im_start|>` 的 token id 作为额外停止序列。

#### 3.6.4 滑动窗口驱逐（`sliding_window_evict`，`LLM.cpp:148-184`）

对话轮数增多后 KV Cache 会溢出。策略：空间不足时用 `llama_memory_seq_rm` 丢弃**最旧的对话中段**，用 `llama_memory_seq_add` 把剩余 token 的位置编号前移——**System Prompt（人设定义，位于 KV 头部）永不驱逐**；极端情况下清空 KV 冷启动。

#### 3.6.5 上下文重建（`rebuild_context`，`LLM.cpp:186-222`）

打断发生时，decode 在中途被中止。对含循环状态层（SSM/递归层）的 hybrid 架构模型，KV Cache 无法用 `seq_rm` 干净回滚，残留的不一致状态会导致下一轮推理直接断言崩溃。因此采用最稳妥的方案：**整个销毁并重建 llama_context**（权重仍在内存中，重建开销可接受），重建后重新注册打断回调、重建采样器、`n_past=0`。

#### 3.6.6 生成主循环（`generate_response`，`LLM.cpp:224-367`）

1. 记忆路由：`n_past==0` 说明 KV 是空的（冷启动），先 prefill System Prompt（中文人设"小萨"）；非首轮只追加本轮用户输入（ChatML 模板 + 非思考预填块）；
2. 逐 token decode：每步前后各检查一次 `stop_requested_`；并通过 `llama_set_abort_callback`（`LLM.cpp:230-232`）让 llama.cpp 在长 decode 中途也能回调检查打断标志；
3. 结束条件：模型自产 EOG（结束符）、出现 `<|im_start|>`、达到 `max_predict_`（200 token 硬上限，防长篇输出拖垮体验）、或上下文将满；
4. 分项计时：prefill / decode / sample 三段分开统计（`LLM.cpp:287-360`）——这套计时正是抓到"采样链顺序"问题的工具（见 4.3 节）；
5. 若 decode 曾失败/中止，退出循环后调 `rebuild_context()` 清理现场（`LLM.cpp:364-366`）。

**线程模型**：LLM 类自身不建线程；由 main.cpp 创建 `llm_worker` 线程调用本函数。llama.cpp 内部的计算线程池由调用 `llama_decode` 的线程派生，**自动继承其绑核掩码**——所以只需在 `llm_worker` 入口处绑核（或不绑）即可，这是 `ThreadAffinity.hpp:28-30` 注释说明的重要机制。

### 3.7 TTS —— 语音合成与生产者-消费者流水线

**文件**：`include/TTS.hpp`、`src/TTS.cpp`

#### 3.7.1 TTSContext（单句合成，`TTS.cpp:15-163`）

- `load_model()`（:24-48）用 try/catch 包裹并支持 **provider 自动回退**：SpacemiT EP 对 VITS 模型在创建会话期就会抛异常（穿过 C API 边界），接住后自动回退 cpu provider；
- `synthesize()`（:92-163）：调 `SherpaOnnxOfflineTtsGenerate` 合成单句（说话人 id=12，语速 1.0），异常则静默跳过该句；可选把结果写成调试 WAV（整段缓冲后一次性写盘，避免逐样本写拖慢合成线程）。

#### 3.7.2 TTSPipeline（流水线调度，`TTS.cpp:170-298`）

这是理解多线程编程的好范例——经典的**生产者-消费者模式**：

```mermaid
flowchart LR
    P[生产者: LLM 回调<br/>每凑成一句 pushSentence] --> Q[(sentence_queue_<br/>有界队列, 上限8句<br/>mutex + condition_variable)]
    Q --> C[消费者: tts_worker 线程<br/>逐句合成]
    C --> R1[播放环形缓冲<br/>audio_dev.queueAudio]
    C --> R2[AEC 远端参考<br/>far_end_ref.push]
```

- **同步原语**：`std::mutex`（互斥锁，保护队列）+ `std::condition_variable`（条件变量，队列非空时唤醒消费者/有空间时唤醒生产者）+ `std::atomic<bool> running_`；
- **背压**：队列满 8 句时 `pushSentence()` 阻塞等待（`TTS.cpp:195-208`）——LLM 生成比 TTS 合成快时自然减速，内存有界；
- `ttsWorker()`（:242-298）：线程命名 `tts_worker` 并绑核；取句用移动语义（`std::move`，避免字符串拷贝）；每句打印 RTF，慢于实时时告警；合成结果**双路分发**——一路进播放缓冲，一路进 FarEndRefBuffer 供 AEC 使用；
- `finish()` 推入结束标记（END_MARKER）后 join 等待线程退出；`stop()`（打断场景）立即置标志、唤醒、join、清队列，不等未完成的合成。

**一个易踩的坑**（`TTS.hpp:136-138` 注释）：ORT 的线程池在 `init()` 时就创建了，因此绑核必须在 init 之前由调用方用 `ScopedAffinity` 包住（`main.cpp:479`），事后绑主线程无效。

### 3.8 工具模块

#### 3.8.1 IniParser（`include/IniParser.hpp`，仅头文件 97 行）

零依赖 INI 解析器：`std::map` 嵌套存储 section→key→value，支持 `#`/`;` 注释、首尾空白裁剪，提供 `get/getInt` 等接口。选 INI 格式的原因：无外部依赖、可读性好、板上直接手改。

#### 3.8.2 ThreadAffinity（`include/ThreadAffinity.hpp`）

- `parseRange()`（:36-72）：把 `"0-3,6"` 这类字符串解析成核号集合，剔除超范围的核、去重排序；
- `pinSelf()`：当前线程绑核（`pthread_setaffinity_np`）；
- `ScopedAffinity`（:107-132）：**RAII 守卫**——构造时绑核，析构时恢复原掩码。RAII（Resource Acquisition Is Initialization）是 C++ 惯用法：把资源/状态的获取与释放绑定到对象生命周期，保证异常路径也能正确恢复。典型用途：包住 TTS 的 init，让其内部创建的 ORT 线程池继承绑核设置；
- 头文件注释（:13-32）记录了 X60 上的实测绑核结论（LLM 不绑、TTS 绑 4-7、禁止跨簇掩码），是"注释沉淀实测知识"的好例子。

#### 3.8.3 Timer（`include/Timer.hpp`、`src/Timer.cpp`）

全局计时器：`begin/end(name)` 累计各阶段耗时（次数/总/均/最小/最大），退出时 `report()` 按总耗时降序打印占比。**注意**：内部用静态 `unordered_map`，非线程安全，仅限主线程使用。

---

## 第 4 章 优化措施解析（原理与实现）

本章按"层次"组织全部已落地的优化，每项遵循**问题 → 原理 → 实现 → 效果**的结构。事实来源为 `docs/applied-optimizations.md`、`docs/changelog.md` 与源码。

### 4.1 编译与指令集层

**问题**：默认编译选项只生成最保守的 RISC-V 指令，X60 的向量单元和矩阵单元完全闲置。

**原理**：让编译器按目标 CPU 的真实能力生成代码——用 RVV 向量指令做矩阵乘加、用 IME 私有指令做 int8×int4 点积。

**实现**：

- 板级 profile（`boards/spacemit_x60.cmake:23`）注入 `-march=rv64gcv_zvfh`；
- llama.cpp 的 ggml 计算库开启 `GGML_RVV`、`GGML_RV_ZFH`（半精度向量）、`GGML_RV_ZICBOP`（缓存预取）、`GGML_RV_ZIHINTPAUSE`（`CMakeLists.txt:73-92`）；
- 开启 `GGML_CPU_RISCV64_SPACEMIT` + IME1 规格（`CMakeLists.txt:95-100`），并给 `ggml-cpu` 追加 `-march=..._xsmtvdotii`（`CMakeLists.txt:116-119`），生成 `vmadot` i8i4 GEMM 内核；
- 交叉编译时 `GGML_NATIVE=OFF`（`CMakeLists.txt:70`）——交叉编译器无法"检测主机 CPU"，必须显式声明目标能力。

**验证方法**：`objdump -d` 反汇编后 grep `vmadot`，实测 160 条，证明 IME 内核真正编进了二进制。

**配套 patch（正确性修复）**：`patches/llama-cpp-spacemit-ime.patch`——SpacemiT 厂商 fork 的 ggml 中，IME 版 NORM/RMS_NORM 算子**忽略归一化权重（gamma/beta）**，导致 LLM 输出错乱。patch 删除该算子的 IME 声明，让它回退到普通 CPU 实现。这是典型的"芯片勘误软件规避"。

### 4.2 推理后端层（SpacemiT ORT EP）

**问题**：ONNX 模型（ASR/VAD/TTS）默认跑在纯 CPU 后端，未利用 RVV+IME。

**原理**：把 ONNX Runtime 的执行提供器切到 SpacemiT EP，让厂商优化的算子实现接管计算。

**实现与实测结论**：

- 三个模块的 provider 均可通过 ini/CLI 配置（`asr.provider`、`vad.provider`、`tts.provider`）；
- **实测只有 VAD 留在 spacemit EP**：ASR 模型含 uint8 权重 EP 不支持、TTS（VITS）有算子不兼容，两者均回退 cpu；
- 异常防护：所有可能抛 EP 异常的调用（TTS 建会话/合成、VAD 推理）都包 try/catch，TTS 建会话失败自动回退 cpu——因为 C++ 异常穿过 C API 边界不处理会直接终止进程；
- 配套 patch：`patches/sherpa-onnx-spacemit-ep-env.patch` 让 sherpa-onnx 透传 5 个 `SPACEMIT_EP_*` 环境变量（子图 dump、逐算子 profile 等），否则上板排障无从下手。

**方法论启示**（`docs/defense-qa.md`）：每个回退决策都有环境变量级实验证据支撑，"每一步都有证据，不是猜的"。

### 4.3 LLM 推理层（优化密度最高）

| 优化 | 问题 | 原理 | 实现 | 效果 |
|---|---|---|---|---|
| KV Cache Q8_0 量化 | decode 阶段受内存带宽限制 | KV 缓存每 token 都要读写，量化后带宽占用减半 | `LLM.cpp:87-89` 设 `type_k/type_v=Q8_0` | 与下两项合计 decode 1.0–1.4 → 1.88 tok/s（+40~90%） |
| Flash Attention | 注意力计算的中间矩阵占内存、访存多 | 重排计算顺序，分块计算避免物化完整注意力矩阵 | 同上 `flash_attn_type=ENABLED` | 同上 |
| prefill/decode 线程解耦 | prefill 可并行但沿用 decode 线程数 | prefill 吃满 8 核、decode 保持 4 线程 | `n_threads_batch=8`（ini 配置） | 同上 |
| **采样链顺序重排** | sample 阶段每 token 耗时 220ms | top_p 对全词表（约 248K 个 logit）做 softmax+排序；先 top_k(40) 截断后 top_p 开销可忽略 | `LLM.cpp:41-62` 调整 chain 顺序 | **220 → 6 ms/token** |
| KV 滑动窗口驱逐 | 多轮对话 KV 溢出 | 丢最旧中段、位置前移、System Prompt 钉住不动 | `LLM.cpp:148-184` | 支撑无限轮对话 |
| 模板级非思考预填 | Qwen3 思考模式白白生成大段 think token | 预填空 `<think></think>` 块，模型直接进入回答 | `LLM.cpp:101-109` + 每轮拼接 | 物理/比较类问题零 think token |
| 输出长度治理 | 模型偶尔生成 30s 长篇回答 | 硬上限 + 额外停止序列 | `n_predict=200` + `<|im_start|>` stop | 杜绝尾部失控 |
| System Prompt 精简 | prefill 慢 | prompt 越长 prefill 越久 | 人设文案 110 → 55 字符 | **prefill 3214 → 1825ms（-43%）** |

**重点展开：采样链顺序为什么值得单独讲**

这是"应用层瓶颈"的典范案例。llama-bench 等标准基准测试**不含采样阶段**，所以裸基准与应用实测之间出现巨大 gap 时，问题往往藏在应用层。项目通过给生成循环加 prefill/decode/sample 分项计时（`LLM.cpp:287-360`）才定位到它。教训（`docs/defense-qa.md` Q3.2）：**"采样器顺序也是性能旋钮"，裸测与应用的差距常藏在应用层**。

**重点展开：非思考模式的三连败与正解**

1. 方案一：prompt 里写"不要思考"——模型不听话，失败；
2. 方案二：logit bias 屏蔽 think token——事后证明从未生效，失败；
3. 方案三（正解）：利用 Qwen3 chat 模板的 `enable_thinking=false`，在 assistant 起始位置预填一个**空的** `<think>\n\n</think>\n\n` 块，模型"看到"思考已完成，直接输出回答。判定能否使用该技巧的方法：tokenize 检查 `<think>`、`</think>` 是否各为单个 token。

### 4.4 流水线与延迟层（首响 10-30s → ~6s 的主战场）

**问题**：即使各模块各自够快，"LLM 全部生成完 → TTS 全部合成完 → 开始播放"的串行流程也会把延迟叠加到不可接受。

**原理**：流水线并行——LLM 生成出第一句就立即送 TTS 合成，合成完立即播放，后续句子边生成边合成边播。首响延迟 ≈ 首句生成时间 + 首句合成时间，与回答总长度无关。

**实现**：

1. **分句策略**（`main.cpp:695-725`）：强标点立即切、逗号 ≥2 码点也切、首句满 8 码点无标点强制切（`tts.first_sentence_len` 可配）；
2. **生产者-消费者队列**（`TTS.cpp:242-298`，见 3.7.2）；
3. **TTS 调试 WAV 开关化**（`tts.debug_wav`）：原实现每句逐样本写磁盘，拖慢合成线程，改为默认关闭；
4. 与 4.3 的 prompt 精简叠加，真实对话首响从 10–30s 压到 **约 6s**（2026-08-30 实测达标）。

### 4.5 系统与调度层

**线程亲和绑核**（`ThreadAffinity.hpp`）——基于 X60 双簇拓扑的实测结论：

- **LLM 不绑核**：prefill 需要全 8 核，绑 0-3（单簇）实测慢 3.5 倍（3.6s → 12.5s/90 token）；
- **TTS 绑 4-7**（第二簇）：与 LLM 隔离，避免争抢；
- **跨簇掩码绝对禁止**：decode 实测慢 2.5 倍；
- 线程命名（`llm_worker`/`tts_worker`/`ma_capture`/`ma_play`）：让监控脚本能按线程名归因 CPU 占用。

方法论启示：**亲和性必须按负载实测，不能照抄经验**——"绑核提升性能"在本项目的 LLM 上是反例。

### 4.6 音频链路层

- **16kHz 直采**（零重采样，见 3.2）；
- **8kHz 播放**：电话级带宽足够语音可懂度，降低播放与 AEC 负载——板上实测的优化值，不是 bug（`docs/architecture.md` 特别注明）；
- **单 VAD 实例双态复用**：IDLE 检测开口、PLAYBACK 检测打断，`reset()` 切换，省一份模型内存；
- **预分配一切**：AEC 工作缓冲、FarEndRefBuffer 4s 容量、播放环缓用户态内存、TTS 调试 WAV 整段缓冲——实时系统中"避免热路径上的堆分配"是通则（分配内存可能触发不可预测的延迟）。

### 4.7 可观测性体系（"测不准就无法优化"）

- `scripts/monitor_res.sh`：板上纯 /proc+sysfs 采集（无外部依赖），每 tick 输出 CSV：各核 CPU/频率/温度/voice_bot 各线程 CPU；
- `scripts/analyze_res.py`：开发机上把 CSV 变成报告（各核打满占比、降频检测、线程 Top N、结论建议）；
- `scripts/run_experiments.sh` + 实验矩阵 TSV：批量 A/B 对照实验，输出 25 列聚合 CSV；
- `scripts/bench_llm_board.sh`：板上裸基准（llama-bench），参数镜像线上配置；
- `Timer` 全局计时 + LLM 分项计时 + `--test-llm/--test-asr/--test-tts` 自测模式。

**测量纪律**（`docs/defense-qa.md` 第 0 节）：单变量对照、一键回退、冷热分开报、裸 bench 与应用级分开归因、**反例也存档**（绑核、logit bias、TTS EP 三大证伪案例都记录在案）。

### 4.8 已评估但未实施的方向（为什么"不做"也是工程决策）

引自 `docs/applied-optimizations.md` 附录与 changelog 2026-09-03 收尾决策：

- **保留的可选项**（零架构变化）：`-march/-mtune` 追加 zba/zbb 等扩展（收益个位数 %）；ASR 线程数 4→8 A/B；THP 大页（KV Cache+权重约 1GB，减少页表开销）；
- **已否决**：投机解码（小模型起草+大模型验证，预期 decode 3.9→5-6 tok/s，但需 300-450 行改造且有 tokenizer 兼容风险）、ASR EP 恢复（依赖外部厂商升级，不可控）、kokoro TTS 替换（现有 RTF 已达标）、LTO/PGO（动态链接下收益小成本高）、状态机重构（纯可维护性收益但回归风险高）。

否决理由的核心（changelog 原意）：**"复杂系统稳定性差，也无法沉淀稳定方法论"**——在资源有限的端侧场景，简单可靠的方案优于激进复杂的方案。

---

## 第 5 章 编译解析

### 5.1 构建系统总览

项目用 **CMake**（跨平台构建系统生成器）组织构建，核心文件分工：

```mermaid
flowchart TD
    S[scripts/build_riscv.sh<br/>或 build_x86.sh] --> C[CMakeLists.txt<br/>主构建脚本]
    C -->|RISC-V| T[toolchain-riscv.cmake<br/>调度入口, 仅按 BOARD 变量 include 板级文件]
    T --> B[boards/&lt;BOARD&gt;.cmake<br/>编译器路径/sysroot/-march/加速开关]
    C --> TP1[third_party/llama.cpp<br/>add_subdirectory]
    C --> TP2[third_party/sherpa-onnx]
    C --> TP3[third_party/whisper.cpp]
    C --> TP4[third_party/speexdsp<br/>只挑 3 个 .c 编成静态库]
    C --> EXE[voice_bot 可执行文件]
```

**设计亮点：板级 profile 机制**。`CMakeLists.txt` 本身**不设置任何 `-march`**（`:12-13` 注释），一切板卡差异收敛到 `boards/<BOARD>.cmake`（编译期）+ `boards/<BOARD>.ini`（运行期默认值）。移植新板卡只需新增两个文件，不改主构建脚本和源码。

### 5.2 CMakeLists.txt 逐段解析（共 261 行）

1. **基础**（`:1-8`）：CMake ≥ 3.10，C++17 强制；
2. **架构识别**（`:15-57`）：交叉编译时处理器名由 toolchain 文件注入；x86 路径逐条探测追加 `-mavx2 -msse4.2 -mfma`；RISC-V 路径强制要求 `BOARD_NAME` 已定义，否则报错——防止有人忘了用 toolchain 文件；
3. **llama.cpp 引入**（`:62-119`）：关闭 tests/examples/server；RISC-V 下 `GGML_NATIVE=OFF`，按板开关 RVV/Zfh/Zicbop/Zihintpause 与 IME；关闭 BLAS/CUDA/Metal 等无关后端；
4. **whisper.cpp 引入**（`:121-128`）：备用 ASR，同样关闭无关后端；
5. **sherpa-onnx 引入**（`:130-145`）：开启 C API；仅当板级开关 `BOARD_ENABLE_SPACEMIT_ORT` 时设 `SHERPA_ONNX_ENABLE_SPACEMIT=ON` 且**强制 `BUILD_SHARED_LIBS=ON`**——因为 SpacemiT ORT 只发布动态库（.so），只能动态链接。注意 llama/whisper 在此之前已引入，不受此开关影响；
6. **speexdsp**（`:155-170`）：不走其子模块自己的构建系统，而是直接挑 `mdf.c`/`fftwrap.c`/`smallft.c` 三个源文件编成静态库 `speexdsp-aec`（定义 `USE_SMALLFT FLOATING_POINT` 宏）——只取所需最小子集，依赖最小化；
7. **链接**（`:202-230`）：`voice_bot` 依次链接 whisper → llama → sherpa-onnx-c-api → speexdsp-aec，UNIX 下追加 pthread/dl，找到 ALSA/PulseAudio 才链接；
8. **RPATH**（`:212-217`）：RISC-V + SpacemiT ORT 时把运行时库搜索路径设为 `$ORIGIN/lib`——即程序运行时从自身所在目录旁的 `lib/` 子目录找 `libonnxruntime.so` 等动态库，部署时只需整个目录拷贝，无需安装到系统路径。

### 5.3 交叉编译链

- `toolchain-riscv.cmake`（32 行）只做一件事：按 `-DBOARD`（默认 `spacemit_x60`）include 对应的 `boards/<BOARD>.cmake`；
- `boards/spacemit_x60.cmake` 指定：工具链根 `/opt/spacemit`（前缀 `riscv64-unknown-linux-gnu-`）、sysroot（强制）、`-march=rv64gcv_zvfh -mabi=lp64d`、全部加速开关 ON；
- `boards/generic_riscv.cmake`（纯 `rv64gc`，无向量）与 `boards/generic_rvv_riscv.cmake`（有 RVV 无 IME）用于其他板卡。

### 5.4 构建脚本

```bash
# x86 开发机本机构建（产物 build/voice_bot）
./scripts/build_x86.sh

# RISC-V 交叉编译（默认 BOARD=spacemit_x60，产物 build_riscv/voice_bot）
./scripts/build_riscv.sh
BOARD=generic_riscv ./scripts/build_riscv.sh   # 通用板卡
```

脚本本体只有几行：进入仓库根 → `cmake -B <构建目录> -DCMAKE_BUILD_TYPE=Release [-DCMAKE_TOOLCHAIN_FILE=... -DBOARD=...]` → `cmake --build -j$(nproc)`。

**环境要求**（RISC-V 构建）：

1. SpacemiT 交叉工具链安装在 `/opt/spacemit`（可用 `-DTOOLCHAIN_ROOT=` 覆盖）；
2. 首次构建时 sherpa-onnx 会从网络下载 SpacemiT ORT 包（`spacemit-ort.riscv64.2.0.1.tar.gz`），离线环境需预先放置到约定目录。

### 5.5 第三方依赖（git 子模块）

`.gitmodules` 声明 5 个子模块，均以提交哈希钉住版本：

| 子模块 | 用途 | 版本线索 |
|---|---|---|
| llama.cpp | LLM 推理引擎 | gguf-v0.17.1 之后约 2524 提交 |
| sherpa-onnx | ASR/VAD/TTS 推理框架 | v1.12.23 之后 15 提交 |
| whisper.cpp | 备用 ASR（当前未用） | v1.8.3 之后 2 提交 |
| miniaudio | 音频采集/播放 | 0.11.22 之后 173 提交 |
| speexdsp | AEC 回声消除 | 1.2.1（master） |

**patch 管理纪律**：对子模块的本地修改（两个 `.patch` 文件）不直接提交进子模块，而是另存于 `patches/`——因为父仓库的 git 提交不会携带子模块工作树的改动，克隆后需 `git apply` 恢复。

---

## 第 6 章 项目部署方法

### 6.1 部署全流程

```mermaid
flowchart TD
    A[开发机: 克隆仓库<br/>git submodule update --init] --> B[开发机: git apply patches/*.patch<br/>恢复子模块本地修改]
    B --> C[开发机: 安装 SpacemiT 工具链到 /opt/spacemit]
    C --> D[开发机: ./scripts/build_riscv.sh<br/>交叉编译]
    D --> E[开发机: 下载模型文件<br/>见 6.3 节]
    E --> F[scp 拷贝到开发板:<br/>voice_bot + lib/ + models/ + config/]
    F --> G[开发板: cp boards/spacemit_x60.ini config/default.ini]
    G --> H[开发板: ./voice_bot]
```

各步骤说明：

1. **克隆与子模块**：`git clone` 后必须 `git submodule update --init --recursive`（5 个子模块体量很大，耐心等待）；
2. **应用 patch**：
   ```bash
   cd third_party/llama.cpp && git apply ../../patches/llama-cpp-spacemit-ime.patch
   cd ../sherpa-onnx && git apply ../../patches/sherpa-onnx-spacemit-ep-env.patch
   ```
3. **交叉编译**：见 5.4 节；成功后产物为 `build_riscv/voice_bot`，所需动态库在 `build_riscv/lib/`（RPATH 已设为 `$ORIGIN/lib`，故 `lib/` 必须与可执行文件保持相对位置一起拷贝）；
4. **下载模型**（体积大、不入 git 仓库，README 给了镜像链接）：
   - ASR：`sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17`（约 229MB）；
   - LLM：`Qwen3-1.7B-Q4_0.gguf`（约 1GB，Qwen 官方 HuggingFace GGUF）；
   - TTS：`vits-icefall-zh-aishell3`（约 204MB，sherpa-onnx GitHub releases）；
5. **拷贝到板上**：仓库未提供主程序一键部署脚本（`deploy_bench.sh` 只部署 llama-bench 诊断工具），需自行 `scp`：
   ```bash
   scp -r build_riscv/voice_bot build_riscv/lib models config root@<板IP>:/root/voice_bot/
   ```
6. **板上配置**：程序从**当前工作目录**读 `config/default.ini`，按板卡复制对应 ini：
   ```bash
   cp boards/spacemit_x60.ini config/default.ini   # X60
   ```
7. **运行**：`./voice_bot`（VAD 自动模式）或 `./voice_bot --manual`（按住空格说话）。

### 6.2 配置文件字段速查（`config/default.ini.example`）

优先级：**代码默认值 < INI < 命令行参数**。

| 段.键 | 默认 | 含义 |
|---|---|---|
| `mode.type` | `vad` | `vad` 自动检测 / `manual` 按住空格 |
| `models.llm` / `.asr` / `.tts` | 见文件 | 三个模型的路径 |
| `audio.play_rate` | `8000` | 播放采样率 Hz（实测优化值，勿随意改） |
| `audio.capture_device` / `.playback_device` | `default` | ALSA 设备名（`arecord -L` 可查询；X60 上为实测 USB 声卡） |
| `asr.threads` / `.provider` | `4` / `cpu` | 识别线程数；provider 可选 `spacemit`（X60 上 ASR 实测不支持，留 cpu） |
| `vad.provider` | `cpu` | X60 上可配 `spacemit`（唯一走 EP 加速的模块） |
| `tts.threads` / `.provider` / `.affinity` | `2` / `cpu` / 空 | 合成线程数；provider；绑核（X60 配 `4-7`） |
| `tts.debug_wav` | `0` | 调试 WAV 落盘开关（仅排查音质时开，会拖慢合成） |
| `tts.first_sentence_len` | `8` | 首句满 N 码点强制切分压首响，0 关闭 |
| `llm.threads` / `.n_threads_batch` | `4` / `4` | decode 线程数 / prefill 线程数（X60 板配后者为 8） |
| `llm.n_predict` | `200` | 单轮生成 token 硬上限 |
| `llm.affinity` | 空 | X60 实测不绑最优（勿绑单簇） |

### 6.3 命令行参数（`src/main.cpp:212-298`）

- 模式：`--vad`（默认）/ `--manual`；
- 自测：`--test-llm "问题1" ["问题2"...]`、`--test-asr <wav文件>`、`--test-tts "文本"`、`--test-abort <轮次>`（配合 test-llm 验证打断）；
- 覆盖配置：`--llm-model/--asr-model/--tts-model`、`--threads`、`--llm-n-batch`、`--llm-n-predict`、`--asr-threads`、`--tts-threads`、`--asr-provider/--vad-provider/--tts-provider`、`--llm-affinity/--tts-affinity`（如 `"4-7"`）、`--play-rate`、`--capture-device/--playback-device`、`--tts-first-len`、`--tts-debug-wav`、`--config <ini>`。

注意代码内默认模型路径写作 `../models/...`（相对构建目录），故在构建目录内运行最省事。

### 6.4 板上观测与实验（进阶）

```bash
# 终端1：运行助手
./voice_bot

# 终端2：资源监测（每核CPU/频率/温度/各线程CPU，输出CSV）
./monitor_res.sh -c "./voice_bot"        # 或 -p <已运行的PID>

# 开发机：把CSV转成报告
python3 scripts/analyze_res.py res_*.csv --top 10

# 批量A/B实验（LLM/ASR/TTS参数对照）
./scripts/run_experiments.sh -m scripts/experiment_matrix.example.tsv -o results/
```

---

## 第 7 章 疑点与已知不一致（诚实声明）

调查过程中发现以下疑点，如实列出，不做猜测：

1. **SpacemiT ORT 版本不一致**：仓库根的 `spacemit-ort/` 目录是 2.0.2 版，但 `third_party/sherpa-onnx/cmake/onnxruntime-linux-riscv64-spacemit.cmake` 写死下载 **2.0.1**，且本地查找列表不含 `spacemit-ort/` 目录。即本地这份 2.0.2 目前**未接入构建**（`build_riscv/lib/` 实测为 2.0.1）。若想用 2.0.2 需改上述 cmake 文件。
2. **`boards/spacemit_x60.cmake:57` 的 ggml 额外 march 变量未被根 CMakeLists 引用**；实际生效的 `_xsmtvdotii` 追加是 `CMakeLists.txt:116-119` 的硬编码逻辑。两处内容一致，不影响构建，但属冗余。
3. **`build/check.sh` 与 `build/buildtests.sh` 并非本项目产物**：它们是 FetchContent 拉取的 Eigen 库的测试脚本，且其过滤列表为空，实际不可用。本项目自身未配置 ctest 测试用例。
4. **`vits-melo-tts-zh_en/model.int8.onnx` 仅 133 字节**，疑似 Git LFS 指针文件而非真实模型，该 int8 版本不可用（fp32 版正常）。
5. `main.cpp:316-318` 的 `setMaxPredict` 重复调用、`StreamingASR` 与 whisper.cpp 的保留未用代码：均为演进遗留，不影响功能，阅读时注意区分"现役"与"退役"代码。
6. `docs/defense-qa.md` 部分表述（如投机解码"暂缓"）早于 2026-09-03 的否决决策，以 `docs/applied-optimizations.md` 附录为准。

---

## 附录 A 推荐学习路径

1. 跑通编译：`./scripts/build_x86.sh`，在 PC 上 `./build/voice_bot --test-llm "你好"`；
2. 读 `src/main.cpp` 主循环，对照第 3.1 节的状态机图；
3. 读 `src/TTS.cpp` 的生产者-消费者队列，对照 3.7.2——这是多线程编程的最佳样本；
4. 读 `src/LLM.cpp` 的采样链与滑动窗口，对照 4.3 节；
5. 读 `include/ThreadAffinity.hpp` 的头注释，理解"实测驱动调优"的方法论；
6. 有余力者读 `docs/defense-qa.md`——它记录了每个决策背后的权衡与失败案例，比成功记录更有教学价值。
