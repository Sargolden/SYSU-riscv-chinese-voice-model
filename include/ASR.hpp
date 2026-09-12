#pragma once

#include <string>
#include <vector>
#include <iostream>
#include "sherpa-onnx/c-api/c-api.h"

/**
 * @brief sherpa-onnx 离线（批式）语音识别（OfflineRecognizer）
 *
 * 基于 SenseVoice 等离线模型，VAD 端点后将整段录音一次性送识别。
 * 相比流式 ASR：精度更高（大模型）、不消耗 CPU 实时解码流、
 * 但无实时部分结果输出（需要在录音结束后等待整段解码）。
 */
class OfflineASR {
public:
    OfflineASR();
    ~OfflineASR();

    OfflineASR(const OfflineASR&) = delete;
    OfflineASR& operator=(const OfflineASR&) = delete;

    bool load_model(const std::string& model_dir, int num_threads = 2,
                    const std::string& provider = "cpu");
    bool isAvailable() const { return recognizer_ != nullptr; }

    /**
     * @brief 转写一段完整音频
     * @param samples 16kHz float32 PCM 音频数据
     * @param n       采样点数
     * @return 识别文本
     */
    std::string transcribe(const float* samples, int n);
    std::string transcribe(const std::vector<float>& audio) {
        return transcribe(audio.data(), static_cast<int>(audio.size()));
    }

private:
    const SherpaOnnxOfflineRecognizer* recognizer_ = nullptr;  ///< 离线识别器
};
