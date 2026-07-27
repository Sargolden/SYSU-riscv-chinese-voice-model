# 项目进展情况（截止7月12日）

## 总体情况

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
    - LLM采用Llama.cpp框架，模型暂定Qwen3VL-2B-Q4_K_M
    - TTS采用sherpa-onnx框架，模型暂定Kokoro_int8_multi_lang_v1_1
## 子模块的情况

### AudioDevice

### VAD

PollVad的作用

### ASR

### LLM

### TTS

TTS.hpp中提供了一个基本类TTSContext, 其负责管理TTS。

同时，TTS.hpp中提供了一个类TTSPipeline，其负责调用TTSContext进行初始化，同时进行后续的流水线合成。



### Main

Main程序中首先构建一套状态机用于控制系统工作状态。

随后定义一个枚举类对程序的工作模式进行选择。
在MANUAL状态下，用键盘触发录音，在VAD情况下，可以使用VAD触发录音。

main函数的执行过程：
1. 读取RUNMODE,判断是否初始化VAD
2. 如果RUNMODE==VAD，初始化VAD，并设置VAD的灵敏值相关参数
3. 初始化Barge_in_vad用于中断
4. 加载ASR/LLM/TTS模型

### CMake

## 问题

# 计划

## 重新分工

### 组长 Main负责 Audio
负责
- Task1 读懂代码，自己写一篇代码解读出来，可以让AI解读你不知道的基本函数与数据类型，但是逻辑一定要自己明白
- Task2 测试程序的短板
    - 用时测试
    - 回答质量测试
- Task3 为各个成员制定详细的计划
- Task4 整理CMake编译的流程
### LLM负责
- Task1 读懂代码，自己写一篇代码解读出来，可以让AI解读你不知道的基本函数与数据类型，但是逻辑一定要自己明白
- Task2 
- Task3
### TTS负责
- Task1 读懂代码，自己写一篇代码解读出来，可以让AI解读你不知道的基本函数与数据类型，但是逻辑一定要自己明白
- Task2
- Task3
### ASR负责
- Task1 读懂代码，自己写一篇代码解读出来，可以让AI解读你不知道的基本函数与数据类型，但是逻辑一定要自己明白
- Task2
- Task3
### VAD负责
- Task1 读懂代码，自己写一篇代码解读出来，可以让AI解读你不知道的基本函数与数据类型，但是逻辑一定要自己明白