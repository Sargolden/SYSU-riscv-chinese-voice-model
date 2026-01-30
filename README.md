## 模型准备
- ASR采用whisper.cpp
- LLM采用llama.cpp引擎，模型选用Qwen3-4B-Q8_0.gguf
- TTS采用sherpa-onnx引擎，模型选用vitis-melo-tts-zh_en

## 具体使用安装可以参考他们的github官方文档与ai
### Clone仓库后，记得在项目文件夹里自己新建ASR、LLAMA、TTS文件夹
### ASR部署教程

Step1.下载whisper仓库

<pre>
mkdir ASR
cd ASR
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