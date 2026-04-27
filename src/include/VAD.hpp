#pragma once

#include <vector>
#include <string>
#include <chrono>
#include <cstddef>
#include <cstdint>

// ==========================================
// 包含 WebRTC VAD 的原版 C 头文件
// 替换掉原来的前向声明，避免声明冲突
// ==========================================
#ifdef __cplusplus
extern "C" {
#endif

#include "webrtc/common_audio/vad/include/webrtc_vad.h"

#ifdef __cplusplus
}
#endif

/**
 * @brief WebRTC VAD 封装类
 *
 * 将 WebRTC VAD 的 C API 封装为 C++ 对象，提供：
 * 1. 逐帧语音活动检测
 * 2. 自动端点检测（VAD 静音超时判定说话结束）
 * 3. 静音裁剪（去除录音首尾的静音段）
 *
 * 使用流程：
 * VADDetector vad;
 * vad.init(16000, VADMode::QUALITY); // 初始化
 * vad.reset();                       // 每轮对话开始前重置状态
 * bool speech = vad.processFrame(data); // 逐帧检测
 * bool endpoint = vad.isEndpoint();     // 检查是否检测到端点
 * auto trimmed = vad.trimSilence(buf);  // 裁剪静音
 */
class VADDetector {
public:
    /**
     * @brief VAD 灵敏度模式
     *
     * 数值越高，判定越严格（更多声音被归类为非语音）。
     * 实际使用中建议从 QUALITY 开始，根据环境噪声调整。
     */
    enum class VADMode {
        LOW_QUALITY = 0,      // 最宽松，适合安静环境
        QUALITY = 1,          // 适中，推荐默认值
        AGGRESSIVE = 2,       // 较严格，适合有背景噪声的环境
        VERY_AGGRESSIVE = 3   // 最严格，仅检测明显语音
    };

    /**
     * @brief 端点检测状态
     *
     * 描述当前 VAD 检测到的语音活动状态，
     * 用于状态机判断何时开始/停止录音。
     */
    enum class SpeechState {
        SILENCE,    // 当前帧为静音
        SPEECH,     // 当前帧为语音，但尚未超过最短时长阈值
        CONFIRMED,  // 已确认语音（连续语音帧超过最短时长），正在说话
        ENDPOINT    // 检测到端点（确认语音后出现持续静音超时）
    };

    VADDetector();
    ~VADDetector();

    // 禁止拷贝（VAD 实例不可共享）
    VADDetector(const VADDetector&) = delete;
    VADDetector& operator=(const VADDetector&) = delete;

    /**
     * @brief 初始化 VAD 检测器
     * @param sample_rate 采样率，必须为 8000/16000/32000/48000
     * @param mode 灵敏度模式，默认 QUALITY
     * @return true 初始化成功
     */
    bool init(int sample_rate, VADMode mode = VADMode::QUALITY);

    /** @brief 重置检测状态（每轮对话开始前调用） */
    void reset();

    /**
     * @brief 处理一帧音频数据
     * @param float_data float32 PCM 数据指针
     * @param num_samples 采样点数（非字节数）
     * @return true 当前帧检测为语音
     */
    bool processFrame(const float* float_data, size_t num_samples);

    /** @brief 获取当前语音活动状态 */
    SpeechState getSpeechState() const;

    /** @brief 检测是否到达语音端点（说话结束） */
    bool isEndpoint() const;

    /** @brief 检测当前帧是否为语音（不含端点逻辑） */
    bool isSpeech() const;

    /**
     * @brief 裁剪音频首尾静音段
     * @param audio float32 PCM 音频数据
     * @param sample_rate 采样率
     * @param vad_mode VAD 灵敏度模式
     * @return 裁剪后的音频数据（可能为空）
     */
    static std::vector<float> trimSilence(
        const std::vector<float>& audio,
        int sample_rate,
        VADMode vad_mode = VADMode::QUALITY
    );

    // ============ 参数配置 ============
    void setSpeechConfirmMs(int ms);
    void setSilenceTimeoutMs(int ms);
    void setFrameLengthMs(int ms);
    int getFrameSamples() const;

private:
    VadInst* vad_handle_;      // 直接使用原版头文件中的 VadInst 类型
    int sample_rate_;
    VADMode mode_;
    int frame_ms_;
    int frame_samples_;

    // 端点检测状态
    SpeechState speech_state_;
    int speech_frames_;
    int silence_frames_;
    int total_speech_frames_;

    // 可调参数
    int speech_confirm_frames_;
    int silence_timeout_frames_;

    // float32 → int16 转换缓冲区
    std::vector<int16_t> int16_buffer_;

    /** @brief float32 PCM 转 int16 PCM */
    static void floatToInt16(const float* src, int16_t* dst, size_t count);
};
