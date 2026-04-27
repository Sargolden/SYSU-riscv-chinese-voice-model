#include "VAD.hpp"


#include <cmath>
#include <algorithm>
#include <iostream>

// ============================================================
// 构造 / 析构
// ============================================================
VADDetector::VADDetector()
    : vad_handle_(nullptr)
    , sample_rate_(16000)
    , mode_(VADMode::QUALITY)
    , frame_ms_(30)
    , frame_samples_(480)
    , speech_state_(SpeechState::SILENCE)
    , speech_frames_(0)
    , silence_frames_(0)
    , total_speech_frames_(0)
    , speech_confirm_frames_(10)    // 30ms × 10 = 300ms
    , silence_timeout_frames_(26)   // 30ms × 26 ≈ 780ms ≈ 800ms
{
}

VADDetector::~VADDetector()
{
    if (vad_handle_) {
        WebRtcVad_Free(vad_handle_);
        vad_handle_ = nullptr;
    }
}

// ============================================================
// 初始化
// ============================================================
bool VADDetector::init(int sample_rate, VADMode mode)
{
    sample_rate_ = sample_rate;
    mode_ = mode;

    // 分配 VAD 实例
    vad_handle_ = WebRtcVad_Create();
    if (!vad_handle_) {
        std::cerr << "[VAD] WebRtcVad_Create() 失败" << std::endl;
        return false;
    }

    // 初始化 VAD 实例
    if (WebRtcVad_Init(vad_handle_) != 0) {
        std::cerr << "[VAD] WebRtcVad_Init() 失败" << std::endl;
        WebRtcVad_Free(vad_handle_);
        vad_handle_ = nullptr;
        return false;
    }

    // 设置灵敏度模式
    if (WebRtcVad_set_mode(vad_handle_, static_cast<int>(mode_)) != 0) {
        std::cerr << "[VAD] WebRtcVad_set_mode() 失败" << std::endl;
        WebRtcVad_Free(vad_handle_);
        vad_handle_ = nullptr;
        return false;
    }

    // 计算帧长对应的采样数
    frame_samples_ = sample_rate_ * frame_ms_ / 1000;

    // 根据帧长重新计算确认帧数和超时帧数
    speech_confirm_frames_ = 300 / frame_ms_;   // 300ms 确认
    silence_timeout_frames_ = 800 / frame_ms_;  // 800ms 超时

    std::cout << "[VAD] 初始化成功"
              << " | 采样率: " << sample_rate_
              << " | 模式: " << static_cast<int>(mode_)
              << " | 帧长: " << frame_ms_ << "ms" << " (" << frame_samples_ << " 采样)"
              << " | 确认帧数: " << speech_confirm_frames_
              << " | 超时帧数: " << silence_timeout_frames_
              << std::endl;
    return true;
}

// ============================================================
// 状态重置
// ============================================================
void VADDetector::reset()
{
    speech_state_ = SpeechState::SILENCE;
    speech_frames_ = 0;
    silence_frames_ = 0;
    total_speech_frames_ = 0;

    // 重新初始化 VAD 实例内部状态（清除历史特征）
    if (vad_handle_) {
        WebRtcVad_Init(vad_handle_);
        WebRtcVad_set_mode(vad_handle_, static_cast<int>(mode_));
    }
}

// ============================================================
// 逐帧检测
// ============================================================
bool VADDetector::processFrame(const float* float_data, size_t num_samples)
{
    if (!vad_handle_) return false;

    // 确保帧长匹配
    if (static_cast<int>(num_samples) != frame_samples_) {
        std::cerr << "[VAD] 帧长不匹配: 期望 " << frame_samples_ << " 实际 " << num_samples << std::endl;
        return false;
    }

    // float32 → int16 转换
    int16_buffer_.resize(num_samples);
    floatToInt16(float_data, int16_buffer_.data(), num_samples);

    // 调用 WebRTC VAD 检测
    int result = WebRtcVad_Process(vad_handle_, sample_rate_, int16_buffer_.data(), num_samples);
    bool is_speech = (result == 1);

    // 更新端点检测状态机
    if (is_speech) {
        speech_frames_++;
        silence_frames_ = 0;
        total_speech_frames_++;

        if (speech_state_ == SpeechState::SILENCE) {
            speech_state_ = SpeechState::SPEECH;
        }

        // 连续语音帧超过确认阈值 → 升级为 CONFIRMED
        if (speech_state_ == SpeechState::SPEECH && speech_frames_ >= speech_confirm_frames_) {
            speech_state_ = SpeechState::CONFIRMED;
        }
    } else {
        // 静音帧
        silence_frames_++;
        speech_frames_ = 0;

        // 已确认语音后出现持续静音 → 检查端点
        if (speech_state_ == SpeechState::CONFIRMED && silence_frames_ >= silence_timeout_frames_) {
            speech_state_ = SpeechState::ENDPOINT;
        }

        // 未确认语音时回到静音状态
        if (speech_state_ == SpeechState::SPEECH) {
            speech_state_ = SpeechState::SILENCE;
        }
    }

    return is_speech;
}

// ============================================================
// 状态查询
// ============================================================
VADDetector::SpeechState VADDetector::getSpeechState() const
{
    return speech_state_;
}

bool VADDetector::isEndpoint() const
{
    return speech_state_ == SpeechState::ENDPOINT;
}

bool VADDetector::isSpeech() const
{
    return speech_state_ == SpeechState::SPEECH || speech_state_ == SpeechState::CONFIRMED;
}

// ============================================================
// 参数配置
// ============================================================
void VADDetector::setSpeechConfirmMs(int ms)
{
    speech_confirm_frames_ = ms / frame_ms_;
    if (speech_confirm_frames_ < 1) speech_confirm_frames_ = 1;
}

void VADDetector::setSilenceTimeoutMs(int ms)
{
    silence_timeout_frames_ = ms / frame_ms_;
    if (silence_timeout_frames_ < 1) silence_timeout_frames_ = 1;
}

void VADDetector::setFrameLengthMs(int ms)
{
    frame_ms_ = ms;
    frame_samples_ = sample_rate_ * frame_ms_ / 1000;

    // 重新计算确认和超时帧数
    speech_confirm_frames_ = 300 / frame_ms_;
    silence_timeout_frames_ = 800 / frame_ms_;
}

int VADDetector::getFrameSamples() const
{
    return frame_samples_;
}

// ============================================================
// 静音裁剪（静态方法）
// ============================================================
std::vector<float> VADDetector::trimSilence(
    const std::vector<float>& audio,
    int sample_rate,
    VADMode vad_mode)
{
    if (audio.empty()) return {};

    // 创建临时 VAD 实例用于裁剪
    VadInst* trim_vad = WebRtcVad_Create();
    if (!trim_vad) return audio;

    if (WebRtcVad_Init(trim_vad) != 0 ||
        WebRtcVad_set_mode(trim_vad, static_cast<int>(vad_mode)) != 0) {
        WebRtcVad_Free(trim_vad);
        return audio;
    }

    const int frame_ms = 30;
    const int frame_samples = sample_rate * frame_ms / 1000;
    const size_t total_samples = audio.size();

    // 临时 int16 缓冲区
    std::vector<int16_t> int16_buf(frame_samples);

    // 从头部查找第一个语音帧
    size_t first_speech = total_samples; // 默认：无语音
    for (size_t i = 0; i + frame_samples <= total_samples; i += frame_samples) {
        floatToInt16(audio.data() + i, int16_buf.data(), frame_samples);
        int result = WebRtcVad_Process(trim_vad, sample_rate, int16_buf.data(), frame_samples);
        if (result == 1) {
            first_speech = i;
            break;
        }
    }

    // 从尾部查找最后一个语音帧
    size_t last_speech = 0;
    for (size_t i = total_samples; i >= frame_samples; i -= frame_samples) {
        size_t start = i - frame_samples;
        floatToInt16(audio.data() + start, int16_buf.data(), frame_samples);
        int result = WebRtcVad_Process(trim_vad, sample_rate, int16_buf.data(), frame_samples);
        if (result == 1) {
            last_speech = i;
            break;
        }
    }

    WebRtcVad_Free(trim_vad);

    // 无语音数据
    if (first_speech >= last_speech) {
        return {};
    }

    // 返回裁剪后的数据
    return std::vector<float>(
        audio.begin() + first_speech,
        audio.begin() + last_speech
    );
}

// ============================================================
// 内部工具
// ============================================================
void VADDetector::floatToInt16(const float* src, int16_t* dst, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        float s = src[i];
        // 限幅到 [-1.0, 1.0]
        if (s > 1.0f) s = 1.0f;
        if (s < -1.0f) s = -1.0f;
        // 映射到 int16 范围 [-32768, 32767]
        dst[i] = static_cast<int16_t>(s * 32767.0f);
    }
}
