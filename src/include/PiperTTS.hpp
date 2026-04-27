#pragma once

#include <string>
#include <vector>
#include "piper.h"

class TTSContext {
public:
    TTSContext();
    ~TTSContext();

    // 加载模型（传入解压后的模型文件夹路径）
    bool load_model(const std::string& model_dir);

    // 将文本合成为音频浮点数数组
    // speaker_id: 说话人ID (默认0)
    // speed: 语速，1.0为正常 (默认1.0f)
    std::vector<float> synthesize(const std::string& text, 
                                  int speaker_id = 0, 
                                  float speed = 1.0f);

private:
    piper_synthesizer* synth_ = nullptr;
};
