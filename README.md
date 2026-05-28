# 中山大学集成电路学院 2025-2026 大创项目 基于RISC-V的中文语音交互大模型部署
## 项目简介
截至2026年4月27日
此项目为中山大学集成电路 2025-2026 大创项目。
项目的基本情况：
- 开发板环境：MilkV Jupiter M1 16GB RAM
- 开发板系统环境： BianbuOS 2.0
- 功能介绍：
    - 本程序的基本流程为：[VAD/键盘触发——>录音——>ASR——>LLM——>TTS——>播音——>循环]
    - 其中，TTS合成采用了句式流水合成。LLM一句话生成完毕后，TTS就会立马开始合成。
- 各模块介绍
    - VAD采用Google WebRtcVAD，源码存放在third_party/vad文件夹中
    - AudioDevice模块采用Miniaudio
    - ASR采用Whisper.cpp框架，模型暂定ggml-tiny
    - LLM采用Llama.cpp框架，模型暂定Qwen3.5-0.8B-Q5_K_M
    - TTS采用sherpa-onnx框架，模型暂定vits-melo-tts-zh_en
    - 正式模型待选定，预计于五月初选定
- 模块详解项目文件夹下的Core_docs.md，该文档由GLM5.1整理

## 使用教程
### 下载模型

在项目文件夹下自行创建models文件夹
安装aria2c工具

#### 下载ggml-tiny(ASR)
<pre>
cd models
aria2c -c -x 4 -s 4 -o ggml-tiny.bin 'https://hf-mirror.com/ggerganov/whisper.cpp/resolve/main/ggml-tiny.bin?download=true'
</pre>

#### 下载Qwen3.5-0.8B-Q5_K_M模型(LLM)（需要安装好aria2c工具）
<pre>
cd models
aria2c -x 16 -s 16 -k 1M --continue --console-log-level=warn \
https://hf-mirror.com/unsloth/Qwen3.5-0.8B-GGUF/resolve/main/Qwen3.5-0.8B-Q5_K_M.gguf
</pre>
下载完成后请自行更改模型文件名字为Qwen3.5-0.8B-Q5_K_M.gguf

#### 下载vits-melo-tts-zh_en(TTS)
<pre>
cd models
wget https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/vits-melo-tts-zh_en.tar.bz2
tar xvf vits-melo-tts-zh_en.tar.bz2
rm vits-melo-tts-zh_en.tar.bz2
</pre>

### 编译程序
(x86环境)
<pre>
mkdir build
cd build
cmake ..
make -j8
</pre>
（Riscv环境）
待补充

