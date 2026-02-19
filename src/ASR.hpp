#pragma once

#include <string>
#include <vector>
#include <iostream>
#include "whisper.h" // 引用 whisper.cpp 的头文件

class ASRContext {
public:
    ASRContext();
    ~ASRContext();

    // 加载模型
    bool load_model(const std::string& model_path);

    // 核心功能：把音频转成文字
    // 输入：16kHz 的 float32 音频数据
    std::string transcribe(const std::vector<float>& audio_data);

private:
    struct whisper_context* ctx = nullptr;
    struct whisper_full_params wparams;
};