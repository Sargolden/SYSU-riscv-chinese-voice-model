#pragma once

#include <string>
#include <vector>
#include <iostream>
#include "whisper.h" // 引用 whisper.cpp 的头文件

/**
 * @brief whisper.cpp 语音识别封装
 *
 * 加载 Whisper 模型并将 16kHz float32 PCM 音频转写为文本。
 */
class ASRContext {
public:
    ASRContext();
    ~ASRContext();

    /**
     * @brief 加载 Whisper 模型
     * @param model_path 模型文件路径
     * @return true 加载成功
     */
    bool load_model(const std::string& model_path);

    /**
     * @brief 将音频转写为文本
     * @param audio_data 16kHz float32 PCM 音频数据
     * @return 识别出的文本
     */
    std::string transcribe(const std::vector<float>& audio_data);

private:
    struct whisper_context* ctx = nullptr;  ///< Whisper 上下文实例
    struct whisper_full_params wparams;     ///< Whisper 解码参数
};