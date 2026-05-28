# VoiceBot v3.0 部署指南

> 从零开始：下载模型 → 交叉编译 → 上板运行

---

## 1. 环境要求

### 1.1 开发机（x86_64 Linux）

| 项目 | 要求 |
|------|------|
| 操作系统 | Ubuntu 20.04+ 或其他主流 Linux 发行版 |
| CMake | ≥ 3.10 |
| GCC | ≥ 9（支持 C++17） |
| Git | 任意版本 |
| ALSA 开发库 | `libasound2-dev` |

### 1.2 目标板（RISC-V）

| 项目 | 要求 |
|------|------|
| 硬件 | MilkV Jupiter M1（SpacemiT X60, 16GB RAM） |
| 系统 | BianbuOS |
| SSH | `root@100.87.167.22` |
| USB 音频 | 1× USB 麦克风 + 1× USB 扬声器 |

### 1.3 交叉编译工具链

**SpacemiT 官方工具链**（推荐）：

```bash
# 下载地址
https://www.spacemit.com/community/resources-download/Tools/Cross-compilation%20toolchain
# 安装路径：/opt/spacemit/

# 验证安装
/opt/spacemit/bin/riscv64-unknown-linux-gnu-gcc --version
```

工具链文件 `toolchain-riscv.cmake`：

```cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv64)
set(CMAKE_C_COMPILER   /opt/spacemit/bin/riscv64-unknown-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER /opt/spacemit/bin/riscv64-unknown-linux-gnu-g++)
set(CMAKE_FIND_ROOT_PATH /opt/spacemit/sysroot)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
```

> **注意**：必须使用 SpacemiT 官方工具链，不能用 Bootlin 通用工具链。SpacemiT 工具链的 sysroot 路径为 `/opt/spacemit/sysroot`，其中包含目标板的 glibc 和系统头文件。

---

## 2. 获取源码

### 2.1 克隆主项目

```bash
git clone --recurse-submodules https://github.com/Sargolden/SYSU-riscv-chinese-voice-model.git VoiceAssistant
cd VoiceAssistant
```

### 2.2 克隆第三方依赖(如果克隆完已经有第三方库就不用进行下述步骤)

```bash
cd third_party

# llama.cpp（LLM 推理引擎）
git clone https://github.com/ggml-org/llama.cpp.git
cd llama.cpp && git checkout <兼容版本> && cd ..

# whisper.cpp（ASR 推理引擎）
git clone https://github.com/ggml-org/whisper.cpp.git
cd whisper.cpp && git checkout <兼容版本> && cd ..

# sherpa-onnx（TTS 推理引擎）
git clone https://github.com/k2-fsa/sherpa-onnx.git
cd sherpa-onnx && git checkout <兼容版本> && cd ..

# miniaudio（跨平台音频库，header-only）
git clone https://github.com/mackron/miniaudio.git
# 只需要 miniaudio.h，确保路径为 third_party/miniaudio/miniaudio.h

# WebRTC VAD（语音活动检测）
# 需要从 WebRTC 源码中提取 VAD 相关文件
# 目录结构应为：
# third_party/vad/webrtc/common_audio/vad/
#   ├── include/webrtc_vad.h
#   ├── vad_core.c
#   ├── vad_filterbank.c
#   ├── vad_gmm.c
#   ├── vad_sp.c
#   └── vad_stubs.c
```

### 2.3 SpacemiT ORT 运行时库（仅 RISC-V）

SpacemiT ORT 提供 `libonnxruntime.so` 和 `libspacemit_ep.so`，用于 X60 的 RVV+IME 硬件加速。

```bash
# 从 SpacemiT 官方 GitHub 获取
# 仓库：spacemit-com/onnxruntime
# 版本：v2.0.2

# 下载后解压，将 .so 文件放到 sherpa-onnx 的预期路径
# sherpa-onnx 会在 cmake/onnxruntime-linux-riscv64-spacemit.cmake 中自动查找
```

> **重要**：`libonnxruntime.so` 和 `libspacemit_ep.so` 必须来自同一套 ORT 构建，不能混搭版本，否则会出现 `VERS_x.x.x not found` 或 `undefined symbol` 错误。

---

## 3. 下载模型

### 3.1 ASR 模型：Whisper tiny

```bash
mkdir -p models
cd models

# 从 HuggingFace 下载 GGML 格式
wget https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-tiny.bin
```

| 参数 | 值 |
|------|-----|
| 模型大小 | ~75 MB |
| 采样率 | 16000 Hz |
| 语言 | 中文（代码中强制 `language="zh"`） |

### 3.2 LLM 模型：Qwen3VL-2B-Instruct

```bash
# 从 HuggingFace 下载 GGUF 量化格式
# 搜索：Qwen3VL-2B-Instruct Q4_K_M GGUF
wget https://huggingface.co/<量化模型路径>/Qwen3VL-2B-Instruct-Q4_K_M.gguf
```

| 参数 | 值 |
|------|-----|
| 模型大小 | ~1.4 GB（Q4_K_M 量化） |
| 上下文长度 | 4096 tokens |
| 推理线程 | 4 |
| 采样策略 | Temperature(0.7) → TopP(0.9) → TopK(40) |

> **注意**：Qwen3VL 是视觉语言模型，本项目仅使用其文本能力。未来可替换为纯文本模型（如 Qwen2.5-0.5B/1.5B）以减少计算量。

### 3.3 TTS 模型：Kokoro INT8 Multi-lang v1.1

```bash
# 从 HuggingFace 下载
# 搜索：kokoro-int8-multi-lang-v1_1
# 仓库：hexgrad/Kokoro-82M 或社区量化版

git clone https://huggingface.co/csukuangfj/kokoro-int8-multi-lang-v1_1
# 下载完整模型目录，包含以下文件：
mkdir -p models/kokoro-int8-multi-lang-v1_1
cd models/kokoro-int8-multi-lang-v1_1

# 必需文件：
# model.int8.onnx      — INT8 量化模型（~109MB）
# model.onnx            — FP32 原始模型（~310MB，可选）
# voices.bin            — 声音配置
# tokens.txt            — token 映射
# lexicon-zh.txt        — 中文词典
# lexicon-gb-en.txt     — 英式英文词典
# lexicon-us-en.txt     — 美式英文词典
# espeak-ng-data/       — 音素转换数据目录
# dict/                 — 发音词典目录
# date-zh.fst           — 中文日期规则
# number-zh.fst         — 中文数字规则
# phone-zh.fst          — 中文电话号码规则
```

| 参数 | 值 |
|------|-----|
| 模型大小 | ~109 MB（INT8） |
| 输出采样率 | 24000 Hz |
| 输出声道 | 单声道（mono） |
| 推理线程 | 4 |
| Speaker ID | 12 |

---

## 4. 交叉编译

### 4.1 目录结构确认

编译前确保目录结构如下：

```
VoiceAssistant/
├── CMakeLists.txt
├── toolchain-riscv.cmake
├── src/
│   ├── main.cpp
│   ├── AudioDevice_v2.1.cpp / .hpp
│   ├── VAD.cpp / .hpp
│   ├── ASR.cpp / .hpp
│   ├── LLM.cpp / .hpp
│   └── TTS.cpp / .hpp
├── third_party/
│   ├── llama.cpp/
│   ├── whisper.cpp/
│   ├── sherpa-onnx/
│   ├── miniaudio/
│   │   └── miniaudio.h
│   └── vad/
│       └── webrtc/common_audio/vad/...
└── models/
    ├── ggml-tiny.bin
    ├── Qwen3VL-2B-Instruct-Q4_K_M.gguf
    └── kokoro-int8-multi-lang-v1_1/
```

### 4.2 编译命令

```bash
# 创建构建目录
mkdir -p build && cd build

# RISC-V 交叉编译
cmake .. \
    -DCMAKE_TOOLCHAIN_FILE=../toolchain-riscv.cmake \
    -DCMAKE_BUILD_TYPE=Release

# 编译（建议使用多线程加速）
cmake --build . -j$(nproc)
```

### 4.3 编译输出

编译完成后，`build/` 目录下生成：

```
build/
├── voice_bot                          # 主可执行文件
├── libllama.so                        # llama.cpp 动态库
├── libwhisper.so                      # whisper.cpp 动态库
├── libsherpa-onnx-c-api.so            # sherpa-onnx 动态库
├── libonnxruntime.so.1.x.x            # ONNX Runtime（SpacemiT ORT）
├── libonnxruntime.so                  # → libonnxruntime.so.1.x.x（符号链接）
├── libspacemit_ep.so.2                # SpacemiT 执行加速库
├── libspacemit_ep.so                  # → libspacemit_ep.so.2（符号链接）
└── ...（其他 .so 依赖）
```

> **注意**：由于 SpacemiT ORT 要求 `BUILD_SHARED_LIBS=ON`，llama.cpp 和 whisper.cpp 也会编译为 .so，部署时需一并传到板子。

### 4.4 x86 本地编译（开发调试用）

```bash
mkdir -p build-x86 && cd build-x86
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)
```

x86 编译不会启用 SpacemiT ORT，TTS 使用标准 ONNX Runtime。

---

## 5. 部署到板子

### 5.1 打包传输

**推荐方式：tar 打包**（保留符号链接）

```bash
# 在开发机上打包
cd build

# 收集所有运行时文件
mkdir -p deploy/lib
cp voice_bot deploy/
cp libllama.so* deploy/lib/
cp libwhisper.so* deploy/lib/
cp libsherpa-onnx-c-api.so* deploy/lib/
cp libonnxruntime.so* deploy/lib/
cp libspacemit_ep.so* deploy/lib/
# 检查是否有其他 .so 依赖
ldd voice_bot | grep "not found"  # 查看缺失的库

# 打包（保留符号链接）
cd deploy
tar czf ../voice_bot_deploy.tar.gz .

# 传输到板子
scp ../voice_bot_deploy.tar.gz root@100.87.167.22:/root/voice_bot_v2/
```

> **重要**：
> - 用 `tar` 打包保留符号链接，不要用 `scp` 直接传 .so（会解引用符号链接，丢失软链关系）
> - FAT32 U 盘也不支持符号链接，必须用 tar 或 ext4 格式
> - `scp` 手滑少了冒号会创建一个叫 `root@100.87.167.22` 的本地文件，删掉即可

### 5.2 板子端解压

```bash
ssh root@100.87.167.22
cd /root/voice_bot_v2
tar xzf voice_bot_deploy.tar.gz
chmod +x voice_bot
```

### 5.3 传输模型文件

```bash
# 模型文件较大，建议单独传输
scp -r models/ root@100.87.167.22:/root/voice_bot_v2/
```

板子上的最终目录结构：

```
/root/voice_bot_v2/
├── voice_bot                          # 可执行文件
├── lib/                               # 动态库
│   ├── libllama.so → libllama.so.x.x
│   ├── libwhisper.so → libwhisper.so.x.x
│   ├── libsherpa-onnx-c-api.so → ...
│   ├── libonnxruntime.so → libonnxruntime.so.1.x.x
│   └── libspacemit_ep.so → libspacemit_ep.so.2
└── models/
    ├── ggml-tiny.bin
    ├── Qwen3VL-2B-Instruct-Q4_K_M.gguf
    └── kokoro-int8-multi-lang-v1_1/
        ├── model.int8.onnx
        ├── voices.bin
        ├── tokens.txt
        ├── lexicon-zh.txt
        ├── lexicon-gb-en.txt
        ├── lexicon-us-en.txt
        ├── espeak-ng-data/
        ├── dict/
        ├── date-zh.fst
        ├── number-zh.fst
        └── phone-zh.fst
```

### 5.4 验证 RPATH

```bash
# 确认可执行文件的 RPATH 设置正确
readelf -d voice_bot | grep RPATH
# 应输出：RPATH  Library rpath: [$ORIGIN/lib]

# 如果 RPATH 不正确，用 patchelf 修正
patchelf --set-rpath '$ORIGIN/lib' voice_bot
```

### 5.5 验证 USB 音频设备

```bash
# 查看音频设备列表
aplay -l
arecord -l

# 确认设备名
# 扬声器：CARD=Device（GeneralPlus USB Audio Device）
# 麦克风：CARD=Device_1（Generalplus Usb Audio Device）
```

> **注意**：USB 口位置会影响 ALSA 卡号分配。代码中使用 ALSA 设备名（`plughw:CARD=Device,DEV=0`）而非卡号，换口不影响。但如果两个 USB 设备 VID:PID 相同，只能靠设备名区分。

---

## 6. 运行

### 6.1 启动程序

```bash
cd /root/voice_bot_v2

# VAD 模式（默认，自动检测语音）
./voice_bot

# 手动模式（按住空格录音）
./voice_bot --manual

# 查看帮助
./voice_bot --help
```

### 6.2 预期输出

```
--- Voice Bot (Full Pipeline) ---
录音环形缓冲区初始化成功
录音设备初始化成功，采样率: 44100，声道: 1
播放环形缓冲区初始化成功
播放设备初始化成功，采样率: 22050，声道: 2
AudioDevice 构造完成
[VAD] 初始化成功 | 采样率: 16000 | 模式: 1 | 帧长: 30ms (480 采样) | ...
Loading Whisper (ASR)...
Loading Qwen (LLM)...
Loading Sherpa (TTS)...

==========================================
  System Fully Ready!
  Mode: VAD (Auto Voice Detection)
  Just speak, system will auto-detect.
  Press [ESC] to quit.
==========================================

[VAD] Speech detected, recording...
 [VAD] Endpoint detected.
[Recognizing]...
[You]: 你好
[AI]: [Thinking process...]
<思考内容...>
[Speaking...]
你好！我是小萨，很高兴认识你。
[TTS] "你好！我是小萨，很高兴认识你。" 合成 234ms, 音频 0.8s ✓
```

### 6.3 交互方式

| 操作 | VAD 模式 | 手动模式 |
|------|---------|---------|
| 开始录音 | 自动检测语音 | 按住空格 |
| 结束录音 | 静音超时自动结束 | 松开空格 |
| 打断播放 | 直接说话 | 按空格 |
| 退出程序 | ESC | ESC |

### 6.4 常见问题排查

| 问题 | 可能原因 | 解决方法 |
|------|---------|---------|
| `unable to open slave` | miniaudio 走 default 设备失败 | 代码已硬编码 ALSA 设备名，确认设备名正确 |
| 蜂鸣声/杂音 | TTS 采样率与播放采样率不匹配 | 检查 `AudioFormat::play_rate` 是否等于 TTS 模型输出采样率 |
| 蜂鸣声/变调 | mono→stereo 转换缺失 | 确认 `queueAudio()` 中有 L/R 复制逻辑 |
| TTS 输出垃圾 | VITS-melo 在 RISC-V 上数值异常 | 切换到 Kokoro 模型 |
| `VERS_x.x.x not found` | ORT 版本混搭 | 确保 libonnxruntime.so 和 libspacemit_ep.so 来自同一套构建 |
| `undefined symbol` | .so 版本不匹配或 RPATH 错误 | 检查 RPATH 和 .so 版本 |
| 录音无声 | USB 麦克风卡号变化 | 运行 `arecord -l` 确认设备名 |
| VAD 误触发 | 环境噪声太大 | 调高 `energy_threshold_` 或 `energy_snr_threshold_` |
| VAD 不触发 | 麦克风收音太小 | 降低 `energy_threshold_` 或改用 `LOW_QUALITY` 模式 |

---

## 7. 第三方依赖汇总

| 依赖 | 版本/分支 | 用途 | 许可证 | 来源 |
|------|----------|------|--------|------|
| llama.cpp | 最新 main | LLM 推理 | MIT | https://github.com/ggml-org/llama.cpp |
| whisper.cpp | 最新 master | ASR 推理 | MIT | https://github.com/ggml-org/whisper.cpp |
| sherpa-onnx | 最新 master | TTS 推理 | Apache 2.0 | https://github.com/k2-fsa/sherpa-onnx |
| miniaudio | 最新 | 音频 I/O | Unlicense / MIT | https://github.com/mackron/miniaudio |
| WebRTC VAD | 提取自 WebRTC M94+ | 语音活动检测 | BSD-3 | 内嵌于 `third_party/vad/` |
| SpacemiT ORT | v2.0.2 | ONNX Runtime (RVV+IME) | MIT | https://github.com/spacemit-com/onnxruntime |
| SpacemiT 工具链 | 官方发布 | RISC-V 交叉编译 | - | SpacemiT 官方 |

### 模型文件汇总

| 模型 | 格式 | 大小 | 来源 |
|------|------|------|------|
| Whisper tiny | GGML | ~75 MB | https://huggingface.co/ggerganov/whisper.cpp |
| Qwen3VL-2B-Instruct | GGUF Q4_K_M | ~1.4 GB | https://huggingface.co/Qwen |
| Kokoro INT8 Multi-lang v1.1 | ONNX INT8 | ~109 MB | https://huggingface.co/hexgrad/Kokoro-82M |

---

## 8. 性能参考

### 当前状态（v3.0，MilkV Jupiter M1）

| 阶段 | 耗时 | 备注 |
|------|------|------|
| ASR (Whisper tiny) | 待测量 | - |
| LLM (Qwen3VL-2B Q4_K_M) | 待测量 | 主要瓶颈 |
| TTS (Kokoro INT8) | 待测量 | SpacemiT ORT 加速 |
| 全流程 | ~1-2 分钟 | 目标：10s 以内 |

### 已启用的加速

- ✅ LLM：GGML RVV 向量扩展（`GGML_RVV=ON`）
- ✅ TTS：SpacemiT ORT（RVV+IME 硬件加速）
- ✅ TTS：INT8 量化模型（109MB vs 310MB FP32）
- ✅ LLM-TTS：流水线并行（逐句推送，LLM 生成与 TTS 合成重叠）

### 待优化方向

- 🔲 关闭 Qwen3 thinking（`/no_think` 或 `enable_thinking: false`）
- 🔲 限制 LLM max_tokens（80-128）
- 🔲 替换为纯文本小模型（0.5B-1.5B）
- 🔲 更激进量化（Q4_K_M → Q4_K_S 或 Q3）
- 🔲 缩短上下文窗口（保留 2-3 轮对话）
- 🔲 whisper.cpp 确认 RVV 已启用
