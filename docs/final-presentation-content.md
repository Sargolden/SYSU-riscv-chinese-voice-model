# 结题 PPT 内容整理

> 依据当前源码、板级配置、第三方后端实现和测量脚本重新整理。本文不引用 `docs/` 或 `defense_metrics/` 中的历史性能数字；所有性能数据均应在最终板卡、最终二进制和最终配置上重新测量。
>
> 建议按 16～17 页组织，主线是：**完整离线语音系统 → 交互链路软件设计 → 模型/算子/数据格式到 X60 硬件的映射 → 可复现的最终结果**。
> 文中的源码位置供准备答辩时备查，不必全部放进 PPT。

---

## 1. 软件整体框架

### 第 1 页：一套完全运行在端侧的中文语音交互系统

**核心一句话：** 在 MilkV Jupiter M1（SpacemiT X60）上，将语音检测、中文识别、本地大模型回复、中文语音合成和播放中打断整合为一套离线系统，不依赖云端服务。

**建议主图（Mermaid，可直接渲染后导出为 SVG）：**

```mermaid
flowchart TB
    MIC["麦克风<br/>16 kHz 单声道"]
    SPK["扬声器"]

    subgraph APP["C++ 应用层：音频流与交互状态机"]
        direction LR
        AUDIO["AudioDevice<br/>miniaudio 环形缓冲"]
        VAD["Silero VAD<br/>语音分段 / 打断判定"]
        ASR["SenseVoice ASR<br/>int8 / 中文识别"]
        LLM["Qwen3 LLM<br/>Q4_0 权重 / Q8 KV"]
        SEG["token 分句<br/>有界队列"]
        TTS["VITS TTS<br/>句子级合成"]
        AEC["SpeexDSP AEC<br/>30 ms 帧"]
        REF["FarEndRefBuffer<br/>播放参考 / 重采样"]
    end

    subgraph SOC["SpacemiT X60：硬件执行资源"]
        direction LR
        CORE["2 簇 × 4 核 RISC-V CPU<br/>标量与通用算子"]
        RVV["RVV 1.0 向量扩展<br/>加载 / 量化 / 转换 / 累加"]
        IME["IME 矩阵扩展<br/>vmadot / xsmtvdotii"]
        MEM["板载内存<br/>模型权重 / KV Cache / PCM"]
    end

    MIC -->|"float32 PCM"| AUDIO
    AUDIO --> VAD
    VAD -->|"语音段"| ASR
    ASR -->|"文本"| LLM
    LLM -->|"token 流"| SEG
    SEG --> TTS
    TTS -->|"PCM"| AUDIO
    AUDIO --> SPK
    TTS --> REF
    AUDIO -->|"播放期间麦克风信号"| AEC
    REF --> AEC
    AEC -->|"去回声语音"| VAD

    VAD -. "SpacemiT ORT EP" .-> RVV
    VAD -. "按算子覆盖调度" .-> IME
    ASR -. "ONNX Runtime CPU" .-> CORE
    TTS -. "ONNX Runtime CPU" .-> CORE
    AEC -.-> CORE
    LLM -. "ggml 通用/向量算子" .-> RVV
    LLM -. "符合条件的 Q4 × Q8 MUL_MAT" .-> IME
    LLM -. "状态机与控制" .-> CORE
    LLM -. "权重 / KV 读写" .-> MEM
    AUDIO -. "音频缓冲" .-> MEM

    classDef io fill:#eef4ff,stroke:#5271a8,color:#17233b;
    classDef sw fill:#f7f7f7,stroke:#666,color:#222;
    classDef hw fill:#fff1dc,stroke:#b66a00,color:#432800;
    class MIC,SPK io;
    class AUDIO,VAD,ASR,LLM,SEG,TTS,AEC,REF sw;
    class CORE,RVV,IME,MEM hw;
```

实线表示音频、文本和控制主链路，虚线表示软件模块到硬件执行资源的映射。图中也保留了当前真实边界：ASR/TTS 默认走 CPU，LLM 使用 RVV/IME，VAD 通过 SpacemiT EP 按算子覆盖调用加速资源。

**模块职责：**

| 模块 | 当前实现 | 在系统中的作用 |
|---|---|---|
| 音频 I/O | miniaudio + 环形缓冲区 | 录音、播放、设备回调和音频缓存 |
| VAD | Silero VAD，经 sherpa-onnx | 自动发现语音起点和终点 |
| ASR | SenseVoice int8，中文 + ITN | 将完整语音段识别为文本 |
| LLM | Qwen3-1.7B Q4_0，经 llama.cpp | 多轮上下文管理和流式文本生成 |
| TTS | icefall VITS，经 sherpa-onnx | 按句合成中文语音 |
| AEC / 打断 | SpeexDSP + 播放参考缓冲 + VAD | 抑制扬声器回声，允许播放中说话打断 |

这里的“流式 TTS”是指**句子级流水线合成与播放**；底层 VITS 仍是离线句子合成，不要讲成逐样本流式神经网络。

备查：`src/main.cpp:187-250`、`src/ASR.cpp:14-46`、`src/LLM.cpp:70-125`、`src/TTS.cpp:49-88`。

### 第 2 页：用状态机组织一轮完整交互

**建议图示：**

```text
                 手动模式：按住空格
        ┌────────────────────────────────┐
        ▼                                │
IDLE ──► RECORDING ──► 识别 ──► GENERATING ──► PLAYBACK
 ▲          松开空格结束          LLM + TTS 并行      │
 │                                                   │
 └──────────── 播放结束 / 用户打断 / 退出 ────────────┘

VAD 模式：IDLE 内持续录音，语音段闭合后直接识别并进入 GENERATING。
```

四个状态的职责：

- **IDLE**：VAD 模式下持续采集并检测语音；手动模式等待按键。
- **RECORDING**：手动模式收集整段音频，松开后送入 ASR。
- **GENERATING**：启动 LLM 工作线程和 TTS 流水线，同时保留 ESC 安全退出能力。
- **PLAYBACK**：继续录音，执行 AEC 和打断检测；播放结束后回到 IDLE。

值得强调的边界：当前实现支持的是**播放阶段语音打断**；LLM 生成阶段只处理 ESC/终止信号，不宣称支持思考阶段语音打断。

备查：`src/main.cpp:24-40`、`src/main.cpp:277-299`、`src/main.cpp:463-585`、`src/main.cpp:588-709`。

### 第 3 页：框架设计的三个特点

1. **端侧闭环**：模型和音频处理都在本地，输入到输出不经过网络 API。
2. **计算与 I/O 解耦**：音频回调负责数据采集/播放，模型推理由独立模块和工作线程承担。
3. **配置与代码解耦**：模型路径、线程数、推理后端、VAD 参数和 CPU 核集均由 INI 配置；同一套程序支持 VAD 和手动两种交互方式。

这一页用于承上启下：下一部分不讲普通 API 调用，而讲为了让系统“可用、低延迟、可打断”所做的软件设计。

备查：`src/main.cpp:80-175`、`include/AudioDevice.hpp:16-42`。

---

## 2. 值得讲的软件细节

### 第 4 页：VAD 不只是“检测有没有声音”

**问题：** 自动语音交互需要同时解决句首丢失、短噪声误触发、停顿收尾和异常状态下语音段不闭合。

**当前设计：**

- 使用 Silero 神经网络 VAD，按语音概率和时长规则切段，而非仅靠音量门限。
- 主循环保留最近 **1 秒**预滚音频；语音段闭合后，将其中最近 **0.5 秒**拼到段首，降低句首被截断的概率。
- `min_speech` 过滤瞬时噪声，`min_silence` 控制说完后的收尾，`max_speech` 限制单段长度。
- 增加看门狗：若检测状态超过 `max_speech + 5s` 仍未闭合，则复位 VAD，避免持续噪声导致系统一直等待。
- 识别结果过短时不进入 LLM，减少无意义生成。

**答辩表达重点：** 这里体现的是模型外围的工程闭环，而不是简单调用一次 VAD API。

备查：`src/main.cpp:285-290`、`src/main.cpp:331-419`。

### 第 5 页：LLM 与 TTS 的句子级并行流水线

**串行问题：** 如果等 LLM 生成整段回答、再合成全部音频、最后播放，首响时间会叠加三个阶段。

**当前方案：**

```text
LLM 生成 token
      │
      ▼
句子缓冲区 ── 强标点 / 逗号 / 首句达到设定长度 ──► 有界句子队列
                                                        │
                                                        ▼
                                                  TTS 工作线程
                                                        │
                                                        ▼
                                                播放环形缓冲区
```

关键细节：

- LLM 每生成一个 token 就通过回调交给上层，不必等待整轮结束。
- 句号、问号等强标点立即切分；逗号也可切分，让 TTS 更早开始。
- 首句没有标点时，默认达到 **8 个 UTF-8 码点**即可提前送 TTS；该阈值可配置或关闭。
- 句子队列上限为 8，TTS 较慢时通过背压限制无限积压。
- TTS 工作线程合成一句就写入播放缓冲区，LLM 可继续生成后续内容。
- ASCII 字母先映射为中文读音，避免中文 VITS 词典遇到英文字母时静默丢字。

**应展示的结论：** 优化的是“首段可播放音频”的到达路径，而不仅是单独提高某个模型的吞吐。

备查：`src/main.cpp:47-78`、`src/main.cpp:469-530`、`src/TTS.cpp:132-237`。

### 第 6 页：AEC + VAD 实现“听得见用户”的播放打断

**问题：** 播放助手语音时，麦克风也会收到扬声器声音。若直接对原始麦克风信号做 VAD，容易把助手自己当成用户。

**当前信号链：**

```text
TTS 输出 ──► 重采样到 16 kHz ──► FarEndRefBuffer ──┐
                                                   ▼
麦克风 ──► 30 ms 分帧 ──► SpeexDSP AEC ──► VAD ──► 连续确认 ──► 停止播放
```

具体设计：

- TTS 每句音频同时进入播放路径和远端参考缓冲；参考信号重采样到 16 kHz，与麦克风/AEC 对齐。
- AEC 以 **480 样本（30 ms）**为一帧，回声尾长配置为 **128 ms**。
- AEC 输出再送入 VAD，连续 **15 帧（约 450 ms）**检测到语音才确认打断，以抑制播放尾回声造成的误触发。
- 如果用户已经开始说下一句话，退出播放时保留 VAD 在途状态，回到 IDLE 继续收完，避免打断后吞掉新句子的开头。
- 已闭合但无人消费的陈旧语音段会被清理，减少环境噪声被误当成下一轮问题。

**答辩表达重点：** 这是“参考信号管理、回声消除、状态机、VAD 状态继承”共同完成的功能，不只是调用 `stopPlaying()`。

备查：`src/AecProcessor.cpp:16-57`、`src/FarEndRefBuffer.cpp:10-70`、`src/main.cpp:591-705`。

### 第 7 页：多轮记忆、生成约束与异常恢复

**多轮上下文：**

- 上下文长度设为 2048 token；System Prompt 固定在 KV Cache 头部。
- 空间不足时只驱逐较旧的对话，保留最近对话，并为新生成预留空间。
- K/V Cache 均使用 Q8_0，并启用 FlashAttention。

**生成控制：**

- 对支持相应特殊 token 的 Qwen3 模型，通过预填空 think 块进入非思考模式，减少无效首 token 开销。
- 采样链先执行 `top_k=40`，再执行 `top_p=0.9`，避免对完整词表做不必要的 softmax 和排序。
- 同时设置结束 token、额外 turn 起始 token 检查和单轮最大生成 token 数，避免异常长回复。

**中断后的正确性：**

- `requestStop()` 与 llama.cpp abort callback 配合中止计算。
- 如果 decode 在中途失败，KV 和循环状态可能已经不一致；当前实现会重建推理上下文，而不是带着脏状态进入下一轮。

备查：`include/LLM.hpp:52-79`、`src/LLM.cpp:40-60`、`src/LLM.cpp:81-120`、`src/LLM.cpp:147-212`、`src/LLM.cpp:214-337`。

### 第 8 页：让系统长期运行的工程细节

可从以下四点中选两点讲，不必全部展开：

- **预分配环形缓冲区**：录音和播放各使用 65536 帧环形缓冲区，设备回调只进行缓冲区读写，播放不足时补静音。
- **有界流水线**：TTS 队列有容量限制，避免生成长期快于合成时内存无限增长。
- **后端异常隔离**：TTS 加载加速后端失败时可回退 CPU；VAD/TTS 推理异常被捕获，避免 C++ 异常穿过 C API 后直接终止进程。
- **可配置部署**：线程数、后端、采样率、声卡和核集不硬编码为唯一板卡配置，便于复测和移植。

备查：`src/AudioDevice.cpp:25-90`、`src/AudioDevice.cpp:127-151`、`src/TTS.cpp:23-46`、`src/TTS.cpp:91-113`、`src/SileroVAD.cpp:53-60`。

---

## 3. 软硬件协同（硬件加速）技术细节

### 第 9 页：从模型清单进一步落到硬件执行位置

| 子系统 | 当前模型/数据表示 | X60 默认后端 | 主要执行资源 |
|---|---|---|---|
| VAD | Silero ONNX | `spacemit` | SpacemiT ONNX Runtime EP，按算子覆盖调用加速资源 |
| ASR | SenseVoice int8 | `cpu` | RISC-V 通用 CPU；当前不宣称 EP 加速 |
| LLM | Qwen3-1.7B Q4_0，KV Q8_0 | llama.cpp / ggml | RVV 1.0 + SpacemiT IME + 通用 CPU |
| TTS | VITS ONNX | `cpu` | RISC-V 通用 CPU；当前不宣称 EP 加速 |
| AEC | SpeexDSP | CPU | RISC-V 通用 CPU |

**这一页最重要的观点：** “模型已经量化”和“模型已经用上硬件加速器”是两回事。软件必须回答三个问题：**哪些算子能卸载、数据以什么格式进入、剩余算子在哪里执行。** 当前设计按模型和算子支持情况选择后端，而不是为了追求宣传口径强行全部启用 EP。

备查：`boards/spacemit_x60.ini:26-59`、`src/ASR.cpp:26-45`、`src/TTS.cpp:23-46`。

### 第 10 页：从 Transformer 执行过程看硬件瓶颈

LLM 的两种运行阶段具有不同的计算特征，因此最终数据必须分别报告：

| 阶段 | 计算方式 | 硬件观察角度 | 对应基准 |
|---|---|---|---|
| Prefill | 一次处理整段输入 prompt，token 间具有较多批量并行机会 | 矩阵形状、线程扩展、数据复用、核间同步 | `pp512`，tok/s |
| Decode | 自回归逐 token 生成，当前 token 依赖上一 token | 权重/KV 读取、串行依赖、采样和线程同步开销 | `tg128`，tok/s |

Transformer 中既有矩阵乘法，也有归一化、注意力、逐元素操作和控制逻辑。IME 只覆盖其中符合条件的矩阵乘法，因此：

- **不能用 IME 的矩阵指令能力代表整网吞吐。**
- **不能只报告一个“大模型速度”而不区分 prefill 和 decode。**
- 即使矩阵计算加速，内存访问、非矩阵算子、线程同步和采样仍可能决定应用级延迟。

这一页把后续优化归纳为两个硬件问题：**如何提高有效计算并行度，以及如何减少数据搬运和无效等待。**

备查：`src/LLM.cpp:256-329`、`scripts/collect_defense_metrics.sh:277-342`。

### 第 11 页：量化不仅压缩模型，也重塑硬件数据通路

**权重：FP16/F32 → Q4**

- 当前 LLM 权重采用 Q4_0，单个权重的有效载荷为 4 bit；相对 16 bit 浮点权重，理想有效载荷约为其 1/4。
- 实际模型还包含量化 scale、块信息和未量化张量，因此不能把“1/4”直接当作整个模型文件的精确压缩比。
- 更小的数据宽度同时降低存储占用和权重读取量，为端侧内存容量与带宽留出空间。

**激活与矩阵计算：F32 → Q8 → 整数点积**

- 进入 IME 路径前，F32 激活需要量化/打包为适合内核的整数格式。
- Q4 权重与 Q8 激活由整数矩阵指令完成点积，再经转换、scale 与浮点累加得到输出。
- 因此加速收益取决于整个内核，而不是单独一条 `vmadot`：量化、重排和后处理也必须高效。

**KV Cache：FP16 → Q8_0**

- K/V Cache 使用 Q8_0，将缓存元素的数据宽度相对 FP16 减半，降低长上下文的容量和访问压力。
- FlashAttention 用于减少注意力中间结果的物化与额外访问。
- KV 滑动窗口限制上下文最大驻留长度，从系统层面约束内存增长。

**适合放在页脚的总结：** 本项目不是“只把模型压小”，而是让**权重格式、激活格式、KV 格式和计算指令形成匹配的数据通路**。

备查：`src/LLM.cpp:81-89`、`src/LLM.cpp:147-174`、`third_party/llama.cpp/ggml/src/ggml-cpu/spacemit/ime.cpp:392-449`。

### 第 12 页：LLM 的 RVV + IME 混合计算路径

**建议图示（Mermaid）：**

```mermaid
flowchart LR
    W["Q4_0 / Q4_1 / Q4_K 权重"] --> PACK["16 行交织重排<br/>匹配内核数据布局"]
    X["F32 激活"] --> Q8["量化与打包为 Q8"]
    PACK --> DOT["IME vmadot<br/>整数矩阵点积"]
    Q8 --> DOT
    DOT --> ACC["RVV 转换、scale 与浮点累加"]
    ACC --> Y["F32 矩阵输出"]
    OTHER["归一化 / 非支持类型<br/>不满足形状条件的算子"] --> CPU["普通 RISC-V CPU 路径"]

    classDef data fill:#eef4ff,stroke:#5271a8,color:#17233b;
    classDef hw fill:#fff1dc,stroke:#b66a00,color:#432800;
    class W,X,Y data;
    class PACK,Q8,DOT,ACC,CPU hw;
```

**编译与 ISA 对应关系：**

- X60 板级配置使用 `rv64gcv_zvfh`，打开 RVV 1.0 和半精度向量支持。
- ggml 根据板级开关启用 RVV、Zfh、Zicbop、Zihintpause 和 SpacemiT IME。其中 Zicbop 面向 cache-block prefetch，Zihintpause 提供等待提示；启用编译支持不等于单独宣称它们带来了多少性能收益。
- SpacemiT 私有 `xsmtvdotii` 扩展只追加给需要的 `ggml-cpu` 目标，避免污染其他目标或导致无该扩展的板卡无法编译。
- RVV 内核通过向量加载、转换和累加处理数据并行部分；IME 通过 `vmadot` 加速匹配的整数点积。

**算子门控条件：** 当前 IME 路径只接受满足权重类型、二维矩阵、F32 输入以及形状约束的 `MUL_MAT`。例如 Q4 权重行数需要满足 16 行重排条件；其他算子回退普通 CPU。这是**图算子选择 + 数据布局 + 量化格式 + ISA**共同决定的混合执行，而非整网卸载。

备查：`CMakeLists.txt:66-126`、`boards/spacemit_x60.cmake:20-57`、`third_party/llama.cpp/ggml/src/ggml-cpu/spacemit/ime.cpp:230-260`、`third_party/llama.cpp/ggml/src/ggml-cpu/spacemit/ime.cpp:847-864`、`third_party/llama.cpp/ggml/src/ggml-cpu/spacemit/ime.cpp:958-997`、`third_party/llama.cpp/ggml/src/ggml-cpu/spacemit/ime1_kernels.cpp:1170-1207`。

### 第 13 页：硬件加速必须以数值正确为前提

**一个适合答辩展开的问题：** SpacemiT 后端原有的 RVV `NORM/RMS_NORM` 路径没有正确处理归一化权重，可能忽略 gamma/beta，导致模型输出错乱。

**当前处理：**

- 不再把 `NORM/RMS_NORM` 声明为该加速路径支持的算子。
- 让这些算子回退到普通 CPU 实现，保留能够正确加速的矩阵乘法路径。
- 通用 RISC-V 构建还通过条件编译隔离 RVV 内建函数，保证无 RVV 的目标可以构建。

**可以提炼的方法论：** 算子是否“能运行”不等于结果正确；加速后端接入需要同时验证数值正确性、算子覆盖和回退路径。对集成电路项目而言，这也是软硬件接口契约的一部分：**硬件/内核提供的语义必须与模型图所要求的语义一致。**

备查：`patches/llama-cpp-spacemit-ime.patch`、`patches/llama-cpp-riscv-quants-non-rvv-guard.patch`、`third_party/llama.cpp/ggml/src/ggml-cpu/spacemit/ime.cpp:973-996`。

### 第 14 页：ONNX 模型采用按模型、按算子的后端策略

- sherpa-onnx 的 `provider` 被暴露到各模块配置，VAD、ASR、TTS 可以独立选择 `cpu` 或 `spacemit`。
- SpacemiT EP 支持环境变量形式的算子类型/名称过滤、子图导出和 profile，便于观察图划分并定位不支持或性能不佳的算子。
- 当前默认只让 VAD 使用 SpacemiT EP；ASR 的 int8 权重和 VITS 的部分算子不强行走该后端。
- TTS 在加速后端创建失败时自动重试 CPU；推理异常也有保护。

**软硬件协同点：** ONNX 图不是天然适合全部卸载。运行时需要依据数据类型和 kernel 实现情况划分子图：可支持的部分进入 EP，其余部分保留 CPU 路径。相比“全开后看能否运行”，这种方式把**算子覆盖、数据类型和回退成本**显式纳入部署决策。

备查：`patches/sherpa-onnx-spacemit-ep-env.patch`、`third_party/sherpa-onnx/sherpa-onnx/csrc/session.cc:265-286`、`src/TTS.cpp:23-46`。

### 第 15 页：核簇、缓存与线程拓扑共同影响有效性能

X60 为 **2 簇 × 4 核**，每簇有独立 L2。数据通路不仅包括“指令算什么”，还包括“数据放在哪里、线程在哪一簇运行”：

```text
板载内存中的 Q4 权重 / Q8 KV
              │
              ▼
       核簇共享 L2 / CPU 核
              │
              ▼
       RVV 向量寄存器与 IME 内核
```

当前配置不是简单地“所有线程都绑核”：

- LLM decode 使用 4 线程，默认不绑核，让调度器选择；prefill 使用 8 线程以利用全部核心。
- TTS 使用 4 线程并绑定 `4-7`，尽量与 LLM 的主要计算分离，降低两个推理任务争抢执行资源和缓存的机会。
- TTS 初始化时通过 `ScopedAffinity` 临时设置主线程掩码，使 ORT 创建的长生命周期线程池继承相同核集；初始化结束后主线程恢复原掩码。
- 所有核集均可通过 INI 调整，通用板卡默认不绑核。

**答辩表达重点：** 峰值指令能力不等于应用有效性能。跨簇数据访问、缓存复用和线程争抢都可能影响结果，因此绑核策略必须由当前板上的 A/B 数据验证，而不是凭核数决定。

备查：`include/ThreadAffinity.hpp:13-31`、`include/ThreadAffinity.hpp:101-132`、`src/main.cpp:179-185`、`src/main.cpp:240-249`、`boards/spacemit_x60.ini:45-59`。

### 第 16 页：同一套代码适配不同 RISC-V 能力等级

```text
toolchain-riscv.cmake
        │ BOARD=<board>
        ▼
boards/<board>.cmake ──► ISA、ABI、工具链、RVV/IME/ORT 开关
boards/<board>.ini   ──► 模型、线程、provider、核集、音频设备
```

当前已有三类配置：

- `generic_riscv`：rv64gc，无 RVV/IME，使用通用 CPU 路径。
- `generic_rvv_riscv`：RVV 1.0 + Zfh，无 SpacemiT 专用单元。
- `spacemit_x60`：RVV + IME + SpacemiT ORT。

这种划分的意义是：**ISA 是二进制兼容边界，不是可有可无的编译参数。** 含 RVV 或私有 IME 指令的二进制不能假定能在不具备对应扩展的核上运行。构建系统据此隔离目标，非 SpacemiT 板卡使用静态 ONNX Runtime 以避开预编译共享库的 ISA 兼容问题；SpacemiT 动态库则通过相对 RPATH 随部署目录解析。

备查：`toolchain-riscv.cmake`、`CMakeLists.txt:102-116`、`CMakeLists.txt:132-143`、`CMakeLists.txt:204-211`。

---

## 4. 值得展示的数据：只采用当前可方便复测的数据

### 4.1 测量原则

- 在**最终 X60 板卡、最终模型、最终 INI、最终二进制**上测量；保存二进制 SHA-256 和配置快照。
- ASR/TTS 固定输入至少重复 3 轮；真实对话建议 5 轮，报告均值、最小值和最大值。
- A/B 实验每次只改变一个配置，并明确区分“当前配置对照”与“历史优化前版本”。当前可复测的对照不能直接冒充旧版本数据。
- 裸模型性能、应用内分段耗时和真实听感首响是不同口径，不混为一个指标。
- 下文所有 `[复测填写]` 都必须由本次采集结果替换；未复测就不写数字。

### 4.2 优先展示的六组数据

| 优先级 | 数据 | 指标与口径 | 适合的 PPT 图形 | 当前测量工具 |
|---|---|---|---|---|
| 1 | LLM 最终性能 | `pp512` prefill tok/s、`tg128` decode tok/s，4/8 线程 | 分组柱状图 | `llama-bench` |
| 1 | 真实交互延迟 | ASR 耗时/RTF、LLM 首 token 时间、整轮生成时间、字/s | 分段时间轴 + 汇总表 | 采集脚本 `dialog` |
| 1 | 用户说完到首次出声 | 秒表或录像测量，至少 5 次 | 均值 + 范围散点图 | 采集脚本 `dialog` 手动录入 |
| 2 | ASR/TTS 实时性 | RTF = 处理耗时 / 音频时长；给出均值、最小、最大 | 柱状图，附 RTF=1 参考线 | `asr_bench`、`tts_bench` |
| 2 | LLM 配置对照 | `f16 KV + noFA`、`q8 K + noFA`、`q8 KV + FA` 三档 | 阶梯柱状图 | `llama-bench --ab` 流程 |
| 2 | 资源与稳定性 | 峰值 RSS、每核 CPU、线程 CPU、频率、峰值温度 | 每核热图/折线 + 摘要 | `monitor_res.sh` |

RTF 小于 1 表示处理速度快于音频实时速度；但 RTF 小不等于端到端首响一定短，首响还包含 VAD 收尾、ASR、LLM 和首句 TTS。

### 4.3 硬件加速的两类证据必须分开

**证据 A：二进制确实包含加速实现**

- `objdump` 统计 `libggml-cpu.so` 中 `vmadot` 指令。
- `readelf`/`ldd` 检查 ONNX Runtime、SpacemiT EP 动态库及 RPATH/RUNPATH。
- 适合放一张终端截图，标题写“加速指令与运行库检查”。

注意：这只能证明**指令被编入二进制**，不能单独证明运行时每轮都覆盖了多少算子，更不能代替性能提升数据。

**证据 B：最终配置的实际性能**

- 用同一最终模型运行 `pp512/tg128`，展示 prefill 和 decode 吞吐。
- 用三档 KV/FlashAttention 配置对照展示当前配置之间的差异。
- 若需要证明 IME/RVV 本身的贡献，应另行构建仅改变对应开关的对照二进制，再用相同模型和参数复测；不能用 x86 结果或旧板卡结果替代。

### 4.4 一键采集流程

开发机交叉构建三个基准目标：

```bash
cmake --build build_riscv --target llama-bench asr_bench tts_bench -j"$(nproc)"
```

其中 `llama-bench` 通常位于 `build_riscv/bin/`，`asr_bench`、`tts_bench` 位于 `build_riscv/`。将它们及所需动态库部署到板端，并让 `collect_defense_metrics.sh` 与 `monitor_res.sh` 位于同一目录。

在板端部署目录执行：

```bash
bash collect_defense_metrics.sh all --ab \
  -b ./voice_bot \
  -i config/default.ini \
  -o defense_metrics/final
```

该流程依次采集环境、IME 二进制证据、LLM 基准、TTS、ASR、真实对话和资源数据，最后生成：

- `report.md`：答辩数据底稿；
- `summary.csv`：PPT 汇总表；
- `bench_baseline.csv`：LLM 原始基准；
- `asr_rtf.csv`、`tts_rtf.csv`：固定输入 RTF；
- `dialog_timing.csv`：逐轮应用内分段耗时；
- `first_response_manual.csv`：人工首响测量；
- `res_*.csv`：资源时间序列；
- `env_snapshot.txt`、`config_snapshot.ini`：环境与配置快照。

也可分阶段执行，避免一次流程过长：

```bash
bash collect_defense_metrics.sh env    -b ./voice_bot -i config/default.ini -o defense_metrics/final
bash collect_defense_metrics.sh ime    -b ./voice_bot -i config/default.ini -o defense_metrics/final
bash collect_defense_metrics.sh bench  -b ./voice_bot -i config/default.ini -o defense_metrics/final --ab
bash collect_defense_metrics.sh asr    -b ./voice_bot -i config/default.ini -o defense_metrics/final
bash collect_defense_metrics.sh tts    -b ./voice_bot -i config/default.ini -o defense_metrics/final
bash collect_defense_metrics.sh dialog -b ./voice_bot -i config/default.ini -o defense_metrics/final
bash collect_defense_metrics.sh report -b ./voice_bot -i config/default.ini -o defense_metrics/final
```

不要使用 `scripts/run_experiments.sh` 采集当前版本：它依赖已经从 `voice_bot` 删除的 `--test-llm/--test-asr/--test-tts` 参数。当前应使用上述外部采集脚本和独立基准工具。

### 4.5 三项延迟指标不要混淆

| 指标 | 起点 | 终点 | 反映的问题 |
|---|---|---|---|
| ASR 耗时 | 日志出现 ASR 转写开始 | 出现识别文本 | 离线识别本身 |
| LLM TTFT | 进入 `[AI]` 生成阶段 | 首个有效 token 输出 | prefill + 首次 decode + 采样等应用路径 |
| 真实首响 | 用户说完 | 扬声器首次发出回答声音 | VAD 收尾 + ASR + LLM + 首句 TTS + 音频链路 |

PPT 中建议用一条时间轴同时标出三者，避免把 TTFT 当成完整首响。

### 4.6 最后一页数据页的推荐版式

**标题：最终板端复测结果**

| 维度 | 最终复测值 | 测量口径 |
|---|---|---|
| LLM prefill | `[复测填写] tok/s` | pp512，注明线程数与 KV/FA 配置 |
| LLM decode | `[复测填写] tok/s` | tg128，注明线程数与 KV/FA 配置 |
| ASR | `[复测填写] RTF` | 固定 `zh.wav`，至少 3 轮 |
| TTS | `[复测填写] RTF` | 固定短/中/长句，至少 3 轮 |
| LLM 首 token | `[复测填写] s` | 真实对话应用内时间戳 |
| 用户说完到首次出声 | `[复测填写] s` | 秒表/录像，至少 5 次 |
| 峰值内存 | `[复测填写] MB` | 对话期间进程 RSS 峰值 |
| 峰值温度 | `[复测填写] °C` | 同一对话监测窗口 |

页脚统一注明：**MilkV Jupiter M1 / SpacemiT X60，模型版本、线程数、二进制哈希和采集日期见附录。**

### 4.7 可选的功能性数据

若希望给“播放中打断”一页补数字，可以现场做 10 次固定测试：助手播放期间开始说话，记录是否停止播放、下一轮句首是否完整。展示“成功打断次数/10”即可；若报告打断延迟，则必须用录像时间戳实测，不能把代码中的 450 ms 确认窗口直接当成端到端实测延迟。

---

## 建议的收尾表达

本项目的重点不是把三个模型简单拼接，而是围绕 RISC-V 端侧条件完成了三层协同：

1. **交互层**：VAD 预滚、LLM/TTS 句子级并行、AEC 播放打断和多轮状态管理；
2. **运行时层**：量化、KV Cache、后端回退、线程拓扑和音频缓冲共同约束设计；
3. **硬件层**：按算子能力使用 RVV、IME 和 SpacemiT EP，同时保留正确、可移植的 CPU 路径。

最后用同一最终版本的复测数据证明性能与资源表现，用真实对话或录像证明完整功能。
