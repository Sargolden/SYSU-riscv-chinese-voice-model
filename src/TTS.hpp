#pragma once

#include <string>
#include <vector>
#include "sherpa-onnx/c-api/c-api.h"

class TTSContext {
public:
    TTSContext();
    ~TTSContext();

    // 加载模型（传入解压后的模型文件夹路径）
    bool load_model(const std::string& model_dir);

    // 将文本合成为音频浮点数数组
    std::vector<float> synthesize(const std::string& text);

private:
    const SherpaOnnxOfflineTts* tts = nullptr;
};