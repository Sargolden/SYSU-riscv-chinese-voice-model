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

// 前向声明 AudioDevice，避免头文件循环依赖
// VAD.cpp 中 #include "AudioDevice_v2.1.hpp" 获取完整定义
class AudioDevice;

/**
 * @brief WebRTC VAD 封装类
 *
 * 将 WebRTC VAD 的 C API 封装为 C++ 对象，提供：
 * 1. 逐帧语音活动检测（双层过滤：能量 + 频谱）
 * 2. 自适应噪声底估计
 * 3. 启动校准阶段
 * 4. 自动端点检测（VAD 静音超时判定说话结束）
 * 5. 静音裁剪（去除录音首尾的静音段）
 * 6. 结构化日志输出（带时间戳和日志级别）
 * 7. 可配置的 SPEECH 状态静音容忍参数
 * 8. 打断（Barge-in）确认参数
 *
 * 双层过滤架构：
 *   原始音频 → [RMS 能量检查] → [WebRTC VAD 频谱检查] → 最终判定
 *   只有能量和频谱同时判定为语音时，才认为是真正的语音。
 *
 * 使用流程：
 * VADDetector vad;
 * vad.init(16000, VADMode::QUALITY);  // 初始化
 * vad.reset();                         // 每轮对话开始前重置状态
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

    /**
     * @brief 日志级别
     *
     * 用于控制 VAD 模块的日志输出粒度。
     * 生产环境建议设为 INFO 或 WARNING 以减少日志量。
     */
    enum class LogLevel {
        DEBUG,    // 详细状态转换信息，含每帧能量数据
        INFO,     // 关键事件（触发、结束、打断、校准完成）
        WARNING,  // 异常但可恢复
        ERROR     // 严重错误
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

    /**
     * @brief 重置检测状态（每轮对话开始前调用）
     *
     * 重置状态机（speech_frames_、silence_frames_ 等），
     * 但保留噪声底估计和校准状态（环境未变，无需重新校准）。
     */
    void reset();

    /**
     * @brief 完全重置（含噪声底和校准状态）
     *
     * 当环境发生显著变化（如换了个房间）时调用，
     * 会清除噪声底估计并重新进入校准阶段。
     */
    void fullReset();

    /**
     * @brief 处理一帧音频数据
     *
     * 处理流程：
     * 1. 计算帧 RMS 能量
     * 2. 校准阶段：仅更新噪声底，不触发状态转换
     * 3. 能量预过滤：RMS 低于有效阈值则判定为静音
     * 4. WebRTC VAD 频谱检测（仅能量通过时执行）
     * 5. 综合判定：能量 AND 频谱均通过才判定为语音
     * 6. 更新状态机
     *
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

    /** @brief 设置语音确认时长（ms），连续语音超过此时长才确认 */
    void setSpeechConfirmMs(int ms);

    /** @brief 设置静音超时时长（ms），确认语音后持续静音超过此时长判定端点 */
    void setSilenceTimeoutMs(int ms);

    /** @brief 设置帧长（ms），仅支持 10/20/30 */
    void setFrameLengthMs(int ms);

    /** @brief 获取每帧采样点数 */
    int getFrameSamples() const;

    /**
     * @brief 设置 SPEECH 状态的静音容忍时长
     * @param ms 容忍毫秒数，默认 240ms
     */
    void setSpeechToleranceMs(int ms);

    /**
     * @brief 设置打断确认帧数阈值
     * @param frames 连续语音帧数达到此值即触发打断
     */
    void setBargeInConfirmFrames(int frames);

    /** @brief 获取打断确认帧数阈值 */
    int getBargeInConfirmFrames() const;

    /**
     * @brief 设置日志级别，低于此级别的日志不输出
     * @param level 最低输出级别
     */
    void setLogLevel(LogLevel level);

    // ============ 能量预过滤配置 ============

    /**
     * @brief 启用/禁用能量预过滤
     * @param enabled true 启用（默认），false 禁用
     *
     * 禁用后仅使用 WebRTC VAD 频谱检测，等同于旧行为。
     * 在非常安静的环境中可以禁用以提高灵敏度。
     */
    void setEnergyFilterEnabled(bool enabled);

    /**
     * @brief 设置绝对最低 RMS 阈值
     * @param threshold RMS 阈值（float32 归一化值）
     *
     * 任何 RMS 低于此值的帧都会被直接判定为静音，
     * 无论 WebRTC VAD 的判定结果如何。
     * 默认值 0.012（约 -38 dBFS），可过滤大部分风扇噪声。
     *
     * 典型参考值：
     * - 0.008：非常灵敏，适合安静环境
     * - 0.012：默认值，适合一般笔记本环境
     * - 0.020：较严格，适合嘈杂环境
     */
    void setEnergyThreshold(float threshold);

    /**
     * @brief 设置 SNR 倍数阈值
     * @param snr_multiplier 信噪比倍数
     *
     * 有效阈值 = max(energy_threshold_, noise_floor_ × snr_multiplier)
     * 默认值 2.5，即语音能量至少是噪声底的 2.5 倍才会被考虑。
     *
     * 典型参考值：
     * - 2.0：较灵敏，适合安静环境
     * - 2.5：默认值，平衡灵敏度和抗噪性
     * - 3.5：较严格，适合嘈杂环境
     */
    void setEnergySNRThreshold(float snr_multiplier);

    /**
     * @brief 设置启动校准时长（ms）
     * @param ms 校准毫秒数
     *
     * 校准期间仅测量噪声底，不触发任何状态转换。
     * 默认 1500ms（50 帧 × 30ms）。
     */
    void setCalibrationDurationMs(int ms);

    /** @brief 是否已完成校准 */
    bool isCalibrated() const;

    /** @brief 获取当前噪声底估计值（RMS） */
    float getNoiseFloor() const;

    /** @brief 获取最近一帧的 RMS 值 */
    float getCurrentRMS() const;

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
    int speech_tolerance_frames_;     // SPEECH 状态静音容忍帧数
    int barge_in_confirm_frames_;     // 打断确认帧数

    // 日志级别
    LogLevel log_level_;

    // 能量预过滤
    bool energy_filter_enabled_;      // 能量预过滤开关
    float energy_threshold_;          // 绝对最低 RMS 阈值
    float energy_snr_threshold_;      // SNR 倍数阈值
    float noise_floor_;               // 自适应噪声底估计
    float noise_floor_alpha_;         // 噪声底 EMA 平滑系数
    float current_rms_;               // 最近一帧 RMS

    // 校准
    int calibration_frames_;          // 校准帧数
    int calibration_count_;           // 当前校准帧计数
    bool calibrated_;                 // 是否已完成校准
    float calibration_min_rms_;       // 校准期间记录的最小 RMS

    // float32 → int16 转换缓冲区
    std::vector<int16_t> int16_buffer_;

    /** @brief float32 PCM 转 int16 PCM */
    static void floatToInt16(const float* src, int16_t* dst, size_t count);

    /** @brief 将 SpeechState 枚举转为可读字符串 */
    static const char* stateToString(SpeechState s);

    /** @brief 计算 float32 PCM 数据的 RMS */
    static float computeRMS(const float* data, size_t count);

    /** @brief 更新噪声底估计（EMA） */
    void updateNoiseFloor(float rms, bool force_update = false);

    /** @brief 内部日志输出 */
    void log(LogLevel level, const std::string& message) const;
};

// ============================================================
// VAD 模块级函数（从 main.cpp 迁移至此）
// 协调 AudioDevice + VADDetector 的高层操作
// ============================================================

/**
 * @brief VAD 轮询结果
 *
 * pollVAD 返回的结构体，携带帧内事件标志。
 * 原始版本只返回最终 SpeechState，多帧处理时中间事件可能丢失。
 */
struct VADPollResult {
    VADDetector::SpeechState final_state;  ///< 本轮处理结束后的 VAD 状态
    bool speech_confirmed;                  ///< 本轮是否发生了 SPEECH→CONFIRMED 转换
    bool endpoint_detected;                 ///< 本轮是否发生了 →ENDPOINT 转换
};

/**
 * @brief 从环形缓冲区中提取数据并逐帧送入 VAD 检测
 *
 * 从 AudioDevice 取出录音数据，拼接残留样本后逐帧送入 VAD，
 * 追踪帧内状态转换事件（speech_confirmed / endpoint_detected）。
 *
 * @param audio_dev        音频设备
 * @param vad              VAD 检测器
 * @param out_buffer       输出缓冲区，累积所有采集到的音频数据
 * @param residual_buffer  残留样本缓冲区，用于凑齐 VAD 帧长（跨轮次保留）
 * @return VADPollResult 包含最终状态和帧内事件标志
 */
VADPollResult pollVAD(
    AudioDevice& audio_dev,
    VADDetector& vad,
    std::vector<float>& out_buffer,
    std::vector<float>& residual_buffer);

/**
 * @brief 检测用户是否正在说话（用于打断场景）
 *
 * 从录音设备取数据送入独立 VAD 实例，检查是否达到 CONFIRMED 状态。
 * 使用独立的确认帧数阈值（barge_in_confirm_frames_），
 * 比正常 VAD 更严格，避免噪声误触发打断。
 *
 * 线程安全说明：此函数仅在主循环中调用，不在 LLM 回调中调用。
 * LLM 回调仅设置标志位，主循环负责检测和执行打断操作。
 *
 * @param audio_dev        音频设备（必须已在录音）
 * @param barge_in_vad     打断检测专用 VAD 实例（独立于主流程 vad）
 * @param residual         残留样本缓冲区（跨轮次保留，凑齐 VAD 帧长）
 * @return true 检测到用户正在说话，应触发打断
 */
bool detectBargeIn(
    AudioDevice& audio_dev,
    VADDetector& barge_in_vad,
    std::vector<float>& residual);
