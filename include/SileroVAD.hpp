#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include "sherpa-onnx/c-api/c-api.h"

/**
 * @brief sherpa-onnx Silero VAD 封装
 *
 * 基于 ONNX 神经网络模型，自动检测语音段起止边界，无需校准、无需手动端点检测。
 *
 * 典型用法：
 * @code
 *   SileroVAD vad;
 *   vad.init("models/silero_vad.onnx");
 *   while (true) {
 *       vad.acceptWaveform(audio_chunk);
 *       if (!vad.isEmpty()) {
 *           auto seg = vad.front();
 *           std::string text = asr.transcribe(seg.samples);
 *           vad.pop();
 *       }
 *   }
 * @endcode
 */
class SileroVAD {
public:
    SileroVAD();
    ~SileroVAD();

    SileroVAD(const SileroVAD&) = delete;
    SileroVAD& operator=(const SileroVAD&) = delete;

    /**
     * @brief 初始化 VAD，加载 Silero 模型
     * @param model_path  silero_vad.onnx 文件路径
     * @param threshold   语音判定阈值 0.0-1.0（默认 0.5，越低越敏感）
     * @param min_silence_duration  最短静音时长（秒），触发语音段结束（默认 0.5）
     * @param min_speech_duration   最短语音时长（秒），避免短暂噪声误触发（默认 0.25）
     * @param max_speech_duration   最长语音时长（秒），超时强制截断（默认 20）
     * @param window_size           窗口大小（512/1024/1536，默认 512）
     * @return true 加载成功
     */
    bool init(const std::string& model_path,
              float threshold = 0.5f,
              float min_silence_duration = 0.5f,
              float min_speech_duration = 0.25f,
              float max_speech_duration = 20.0f,
              int32_t window_size = 512,
              const std::string& provider = "cpu",
              int32_t num_threads = 2);

    bool isAvailable() const { return vad_ != nullptr; }

    /// @brief 喂入 16kHz float32 单声道音频
    void acceptWaveform(const float* samples, int32_t n);
    void acceptWaveform(const std::vector<float>& samples) {
        if (!samples.empty()) acceptWaveform(samples.data(), static_cast<int32_t>(samples.size()));
    }

    /// @brief 是否有已完成的语音段可用
    bool isEmpty() const;

    /// @brief 当前是否正在检测到语音（用于显示"正在听..."）
    bool isDetected() const;

    /// @brief 已完成的语音段数据
    struct Segment {
        std::vector<float> samples;  ///< float32 语音采样
        int32_t start = 0;           ///< 在内置缓冲区中的起始样本索引
    };

    /// @brief 获取第一个已完成的语音段（需调用 pop() 移除）
    Segment front() const;

    /// @brief 移除第一个已完成的语音段
    void pop();

    /// @brief 清空所有已完成的语音段
    void clear();

    /// @brief 重置 VAD 内部状态（每轮对话前调用）
    void reset();

    /// @brief 通知流结束，排空最后一个未完成的语音段
    void flush();

private:
    const SherpaOnnxVoiceActivityDetector* vad_ = nullptr;
};
