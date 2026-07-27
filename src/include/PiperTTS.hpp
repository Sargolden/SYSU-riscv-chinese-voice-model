#pragma once

#include <string>
#include <vector>
#include "piper.h"

/**
 * @brief Piper TTS 引擎封装
 *
 * 提供 Piper 语音合成模型的加载与同步文本转语音接口。
 */
class TTSContext {
public:
    TTSContext();
    ~TTSContext();

    /**
     * @brief 加载 Piper 模型
     * @param model_dir 解压后的模型文件夹路径
     * @return true 加载成功
     */
    bool load_model(const std::string& model_dir);

    /**
     * @brief 将文本合成为音频
     * @param text       待合成文本
     * @param speaker_id 说话人 ID（默认 0）
     * @param speed      语速，1.0 为正常（默认 1.0）
     * @return float32 PCM 音频数据
     */
    std::vector<float> synthesize(const std::string& text,
                                  int speaker_id = 0,
                                  float speed = 1.0f);

private:
    piper_synthesizer* synth_ = nullptr;  ///< Piper 合成器实例
};
