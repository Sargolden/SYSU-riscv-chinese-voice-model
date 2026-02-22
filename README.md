# 截止至week5（26.2.22）

以下是在x86平台Ubuntu 22.04LTS上进行的测试，我想通过在x86上先成功搭建这么一条交互链，然后我们在想办法移植在虚拟环境里试一下。

# 孩子们，我发现你们直接clone我的仓库后在third_party里那三个对应的文件夹里编译就可以了！不用再clone它们!

# 2.21/2.22内容已更新至文末

clone下来没有第三方库，请执行
<pre>
git submodule update --init --recursive
</pre>

## 模型准备
- ASR采用whisper.cpp
- LLM采用llama.cpp引擎，模型选用Qwen3-4B-Q8_0.gguf
- TTS采用sherpa-onnx引擎，模型选用vitis-melo-tts-zh_en

## 具体使用安装可以参考他们的github官方文档与ai
### Clone仓库后，记得在项目文件夹里自己新建models文件夹
### ASR部署教程

Step1.下载whisper仓库（Skip）

<pre>
git clone https://github.com/ggml-org/whisper.cpp.git
</pre>

Step2.下载模型

<pre>
sh ./models/download-ggml-model.sh base.en
</pre>

Step3.编译与测试
<pre>
# 编译（需要Cmake环境）
cmake -B build
cmake --build build -j --config Release

# 测试
./build/bin/whisper-cli -f samples/jfk.wav
</pre>

### LLAMA.CPP部署与使用
Step1.下载llama.cpp仓库（Skip）
<pre>
git clone https://github.com/ggml-org/llama.cpp
cd llama.cpp
</pre>
Step2.建议只使用CPU编译，因为到时候RISC-V板子也只有CPU

cd到third_party/llama.cpp里
<pre>
cmake -B build
cmake --build build --config Release
</pre>
Step3.去Hugging Face上下载Qwen3模型

这里我使用的是镜像站，需要aria2c工具，然后使用下列指令进行下载。
安装aria2c
<pre>
sudo apt update
sudo apt install aria2 -y
</pre>
下载模型

回到主文件夹
<pre>
mkdir models
cd models
aria2c -x 16 -s 16 -c -o Qwen3-4B-Q8_0.gguf \
https://hf-mirror.com/Qwen/Qwen3-4B-GGUF/resolve/main/Qwen3-4B-Q8_0.gguf
</pre>
Step4.尝试运行一下

在主文件夹里有一个qwen_start.sh
运行一下看看能不能正常启动
如果不能，用文本编辑器打开这个脚本，检查头两行，是不是你llama-cli程序和gguf模型所在的路径。

## TTS部署与使用

可以参照 [Sherpa-onnx官方文档](https://k2-fsa.github.io/sherpa/onnx/index.html)，注意翻到最后的TTS，找到vitis-melo-tts-zh_en

到third_party里，打开sherpa-onnx

Step1.编译
<pre>
mkdir build
cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
make -j6 
</pre>

-j后面的数字表示用几个核心来编译

这最后会在/build/bin文件夹下生成一个sherpa-onnx的可执行文件

Step2.下载模型
<pre>
cd /models/sherpa-onnx

wget https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/vits-melo-tts-zh_en.tar.bz2
tar xvf vits-melo-tts-zh_en.tar.bz2
rm vits-melo-tts-zh_en.tar.bz2
</pre>

Step3.运行我写的tts.py脚本应该就可以运行了

记得先激活我的python虚拟环境
<pre>
source .venv/bin/activate
</pre>
然后
<pre>
python3 src/app/tts.py
</pre>



---
## 把它们串在一起！

这里需要多下载一个模型(下到model文件夹里)
<pre>
wget https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-medium-q5_0.bin
</pre>

运行launch.py即可
<pre>
python3 launch.py
</pre>

所需的python库自行查阅

## 2.21 Update

我们已经实现了Pipeline原型的设计，src中包括了源码

模型列表：
- ASR: whisper.cpp + ggml-large-v3-q5_0
- LLM: llama.cpp + Qwen3-8B-Q5_K_M
- TTS: Sherpa-onnx + kokoro-multi-lang-v1_1

记得自己开个models文件夹
<pre>
mkdir models
</pre>

下载Qwen3-8B-Q5_K_M模型(LLM)（需要安装好aria2c工具）
<pre>
cd models
aria2c -x 16 -s 16 -k 1M --continue --console-log-level=warn \
https://hf-mirror.com/Qwen/Qwen3-8B-GGUF/resolve/main/Qwen3-8B-Q5_K_M.gguf
</pre>
下载完成后请自行更改模型文件名字为Qwen3-8B-Q5_K_M.gguf

下载ggml-large-v3-q5_0(ASR)
<pre>
cd models
aria2c -c -x 4 -s 4 -o ggml-large-v3-q5_0.bin 'https://hf-mirror.com/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-q5_0.bin?download=true'
</pre>

下载kokoro-multi-lang-v1_1(TTS)
<pre>
cd models
aria2c -c -x 4 -s 4 'https://github.com/k2-fsa/sherpa-onnx/releases/download/tts-models/kokoro-multi-lang-v1_1.tar.bz2'
tar xvf kokoro-multi-lang-v1_1.tar.bz2
</pre>

程序使用方法：
<pre>
mkdir build
cd build
cmake ..
make -j4
./voice_bot
</pre>
编译过程可能需要一定时间

运行./voice_bot后理论上就可以进入程序了！

团队成员可以尝试自己理解一下代码，以便进行之后的优化与改进。