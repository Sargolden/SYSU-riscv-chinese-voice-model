#include "VAD.hpp"
#include "AudioDevice_v2.1.hpp"

#include <cmath>
#include <algorithm>
#include <iostream>
#include <sstream>
#include <iomanip>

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
    , speech_confirm_frames_(15)        // 30ms × 15 = 450ms（提高确认门槛）
    , silence_timeout_frames_(26)       // 30ms × 26 ≈ 780ms ≈ 800ms
    , speech_tolerance_frames_(8)       // 30ms × 8 = 240ms
    , barge_in_confirm_frames_(10)      // 30ms × 10 = 300ms（提高打断门槛）
    , log_level_(LogLevel::DEBUG)
    , energy_filter_enabled_(true)      // 默认启用能量预过滤
    , energy_threshold_(0.012f)         // 绝对最低 RMS ≈ -38 dBFS
    , energy_snr_threshold_(2.5f)       // SNR 倍数
    , noise_floor_(0.012f)              // 初始噪声底 = 绝对阈值
    , noise_floor_alpha_(0.97f)         // EMA 平滑系数（慢速适应）
    , current_rms_(0.0f)
    , calibration_frames_(50)           // 50 帧 × 30ms = 1.5 秒
    , calibration_count_(0)
    , calibrated_(false)
    , calibration_min_rms_(1.0f)        // 初始化为最大值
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
        log(LogLevel::ERROR, "WebRtcVad_Create() failed");
        return false;
    }

    // 初始化 VAD 实例
    if (WebRtcVad_Init(vad_handle_) != 0) {
        log(LogLevel::ERROR, "WebRtcVad_Init() failed");
        WebRtcVad_Free(vad_handle_);
        vad_handle_ = nullptr;
        return false;
    }

    // 设置灵敏度模式
    if (WebRtcVad_set_mode(vad_handle_, static_cast<int>(mode_)) != 0) {
        log(LogLevel::ERROR, "WebRtcVad_set_mode() failed");
        WebRtcVad_Free(vad_handle_);
        vad_handle_ = nullptr;
        return false;
    }

    // 计算帧长对应的采样数
    frame_samples_ = sample_rate_ * frame_ms_ / 1000;

    // 根据帧长重新计算确认帧数和超时帧数
    speech_confirm_frames_ = 450 / frame_ms_;   // 450ms 确认
    silence_timeout_frames_ = 800 / frame_ms_;  // 800ms 超时
    speech_tolerance_frames_ = 240 / frame_ms_; // 240ms 容忍
    barge_in_confirm_frames_ = 300 / frame_ms_; // 300ms 打断确认

    std::cout << "[VAD] 初始化成功"
              << " | 采样率: " << sample_rate_
              << " | 模式: " << static_cast<int>(mode_)
              << " | 帧长: " << frame_ms_ << "ms (" << frame_samples_ << " 采样)"
              << " | 确认帧数: " << speech_confirm_frames_
              << " | 超时帧数: " << silence_timeout_frames_
              << " | 能量阈值: " << energy_threshold_
              << " | SNR倍数: " << energy_snr_threshold_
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

    // 注意：保留噪声底估计和校准状态，不重置
}

void VADDetector::fullReset()
{
    reset();

    // 完全重置噪声底和校准状态
    noise_floor_ = energy_threshold_;
    calibrated_ = false;
    calibration_count_ = 0;
    calibration_min_rms_ = 1.0f;
    current_rms_ = 0.0f;

    log(LogLevel::INFO, "Full reset | noise_floor reset to " +
        std::to_string(noise_floor_));
}

// ============================================================
// 逐帧检测
// ============================================================
bool VADDetector::processFrame(const float* float_data, size_t num_samples)
{
    if (!vad_handle_) return false;

    // 确保帧长匹配
    if (static_cast<int>(num_samples) != frame_samples_) {
        std::cerr << "[VAD] 帧长不匹配: 期望 " << frame_samples_
                  << " 实际 " << num_samples << std::endl;
        return false;
    }

    // ---- 1. 计算当前帧 RMS ----
    current_rms_ = computeRMS(float_data, num_samples);

    // ---- 2. 校准阶段 ----
    if (!calibrated_) {
        calibration_count_++;

        // 记录校准期间的最小 RMS
        if (current_rms_ < calibration_min_rms_) {
            calibration_min_rms_ = current_rms_;
        }

        // 更新噪声底估计
        updateNoiseFloor(current_rms_, true);

        if (calibration_count_ >= calibration_frames_) {
            calibrated_ = true;

            // 用校准期间最小 RMS 的 2 倍作为噪声底
            float calibrated_floor = calibration_min_rms_ * 2.0f;
            if (calibrated_floor > noise_floor_) {
                noise_floor_ = calibrated_floor;
            }

            log(LogLevel::INFO, "Calibration complete | " +
                std::to_string(calibration_frames_) + " frames (" +
                std::to_string(calibration_frames_ * frame_ms_) + "ms)" +
                " | min_rms=" + std::to_string(calibration_min_rms_) +
                " | noise_floor=" + std::to_string(noise_floor_));
        } else {
            if (calibration_count_ % 10 == 0) {
                log(LogLevel::INFO, "Calibrating... " +
                    std::to_string(calibration_count_) + "/" +
                    std::to_string(calibration_frames_) +
                    " | rms=" + std::to_string(current_rms_) +
                    " | noise_floor=" + std::to_string(noise_floor_));
            }
            return false;  // 校准期间不触发
        }
    }

    // ---- 3. 能量预过滤 ----
    bool energy_pass = true;
    float effective_threshold = energy_threshold_;

    if (energy_filter_enabled_) {
        // 有效阈值 = max(绝对阈值, 噪声底 × SNR倍数)
        effective_threshold = std::max(energy_threshold_,
                                       noise_floor_ * energy_snr_threshold_);

        if (current_rms_ < effective_threshold) {
            energy_pass = false;

            log(LogLevel::DEBUG, "Energy filtered | rms=" +
                std::to_string(current_rms_) +
                " < threshold=" + std::to_string(effective_threshold) +
                " | noise_floor=" + std::to_string(noise_floor_));

            // 非语音帧更新噪声底
            updateNoiseFloor(current_rms_);
        }
    }

    // ---- 4. WebRTC VAD 频谱检测 ----
    bool webrtc_speech = false;
    if (energy_pass) {
        int16_buffer_.resize(num_samples);
        floatToInt16(float_data, int16_buffer_.data(), num_samples);

        int result = WebRtcVad_Process(vad_handle_, sample_rate_,
                                        int16_buffer_.data(), num_samples);
        webrtc_speech = (result == 1);
    }

    // ---- 5. 综合判定：能量通过 AND 频谱通过 ----
    bool is_speech = energy_pass && webrtc_speech;

    // 非语音帧更新噪声底
    if (!is_speech) {
        updateNoiseFloor(current_rms_);
    }

    // ---- 6. DEBUG 日志：帧判定详情 ----
    if (log_level_ <= LogLevel::DEBUG && energy_pass) {
        log(LogLevel::DEBUG, "Frame | rms=" +
            std::to_string(current_rms_) +
            " | threshold=" + std::to_string(effective_threshold) +
            " | energy=PASS | webrtc=" + std::string(webrtc_speech ? "SPEECH" : "SILENCE") +
            " | decision=" + std::string(is_speech ? "SPEECH" : "SILENCE"));
    }

    // ---- 7. 更新端点检测状态机 ----
    SpeechState prev_state = speech_state_;

    if (is_speech) {
        speech_frames_++;
        silence_frames_ = 0;
        total_speech_frames_++;

        switch (speech_state_) {
            case SpeechState::SILENCE:
                speech_state_ = SpeechState::SPEECH;
                break;
            case SpeechState::SPEECH:
                if (speech_frames_ >= speech_confirm_frames_) {
                    speech_state_ = SpeechState::CONFIRMED;
                }
                break;
            case SpeechState::CONFIRMED:
                // P1-4 修复：CONFIRMED 状态下不再递减 speech_frames_
                // 仅靠 silence_frames_ 判断端点，speech_frames_ 保持"连续语音帧数"语义
                // 保持 CONFIRMED
                break;
            case SpeechState::ENDPOINT:
                // ENDPOINT 状态下检测到语音自动恢复
                speech_state_ = SpeechState::SPEECH;
                speech_frames_ = 1;
                break;
        }
    } else {
        silence_frames_++;

        switch (speech_state_) {
            case SpeechState::SILENCE:
                // 保持 SILENCE
                break;
            case SpeechState::SPEECH:
                // 使用可配置容忍帧数
                if (silence_frames_ >= speech_tolerance_frames_) {
                    speech_state_ = SpeechState::SILENCE;
                    speech_frames_ = 0;
                }
                break;
            case SpeechState::CONFIRMED:
                // P1-4 修复：CONFIRMED 状态下不再递减 speech_frames_
                // speech_frames_ 保持为进入 CONFIRMED 时的值，仅靠 silence_frames_ 判断端点
                // 这样 speech_frames_ 始终表示"连续语音帧数"，语义清晰
                if (silence_frames_ >= silence_timeout_frames_) {
                    speech_state_ = SpeechState::ENDPOINT;
                }
                break;
            case SpeechState::ENDPOINT:
                // 保持 ENDPOINT，等待 reset() 或新语音
                break;
        }
    }

    // ---- 8. 状态转换日志 ----
    if (speech_state_ != prev_state) {
        log(LogLevel::INFO, std::string(stateToString(prev_state)) +
            " -> " + std::string(stateToString(speech_state_)) +
            " | rms=" + std::to_string(current_rms_) +
            " | threshold=" + std::to_string(effective_threshold) +
            " | noise_floor=" + std::to_string(noise_floor_) +
            " | speech_frames=" + std::to_string(speech_frames_) +
            " | silence_frames=" + std::to_string(silence_frames_));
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
    speech_confirm_frames_ = 450 / frame_ms_;
    silence_timeout_frames_ = 800 / frame_ms_;
    speech_tolerance_frames_ = 240 / frame_ms_;
    barge_in_confirm_frames_ = 300 / frame_ms_;
}

int VADDetector::getFrameSamples() const
{
    return frame_samples_;
}

void VADDetector::setSpeechToleranceMs(int ms)
{
    speech_tolerance_frames_ = ms / frame_ms_;
    if (speech_tolerance_frames_ < 1) speech_tolerance_frames_ = 1;
}

void VADDetector::setBargeInConfirmFrames(int frames)
{
    barge_in_confirm_frames_ = frames;
    if (barge_in_confirm_frames_ < 1) barge_in_confirm_frames_ = 1;
}

int VADDetector::getBargeInConfirmFrames() const
{
    return barge_in_confirm_frames_;
}

void VADDetector::setLogLevel(LogLevel level)
{
    log_level_ = level;
}

// ============================================================
// 能量预过滤配置
// ============================================================
void VADDetector::setEnergyFilterEnabled(bool enabled)
{
    energy_filter_enabled_ = enabled;
}

void VADDetector::setEnergyThreshold(float threshold)
{
    energy_threshold_ = threshold;
}

void VADDetector::setEnergySNRThreshold(float snr)
{
    energy_snr_threshold_ = snr;
}

float VADDetector::getNoiseFloor() const
{
    return noise_floor_;
}

float VADDetector::getCurrentRMS() const
{
    return current_rms_;
}

bool VADDetector::isCalibrated() const
{
    return calibrated_;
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

const char* VADDetector::stateToString(SpeechState s)
{
    switch (s) {
        case SpeechState::SILENCE:   return "SILENCE";
        case SpeechState::SPEECH:    return "SPEECH";
        case SpeechState::CONFIRMED: return "CONFIRMED";
        case SpeechState::ENDPOINT:  return "ENDPOINT";
        default:                     return "UNKNOWN";
    }
}

float VADDetector::computeRMS(const float* data, size_t count)
{
    if (count == 0) return 0.0f;

    double sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        double s = static_cast<double>(data[i]);
        sum += s * s;
    }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
}

// P1-5 修复：噪声底允许下降
// 旧逻辑：仅在 SILENCE/ENDPOINT 状态下更新噪声底，说话期间完全不更新
// 问题：环境变安静后噪声底无法下降，有效阈值偏高，导致正常语音也可能被过滤
// 新逻辑：说话期间也更新噪声底，但只允许下降（不允许上升），避免语音帧拉高噪声底
void VADDetector::updateNoiseFloor(float rms, bool force_update)
{
    if (force_update ||
        speech_state_ == SpeechState::SILENCE ||
        speech_state_ == SpeechState::ENDPOINT)
    {
        // 非语音状态：正常 EMA 更新（可升可降）
        noise_floor_ = noise_floor_alpha_ * noise_floor_ +
                       (1.0f - noise_floor_alpha_) * rms;

        // 噪声底不能低于绝对阈值
        if (noise_floor_ < energy_threshold_) {
            noise_floor_ = energy_threshold_;
        }
    }
    else if (speech_state_ == SpeechState::SPEECH ||
             speech_state_ == SpeechState::CONFIRMED)
    {
        // P1-5 修复：说话期间只允许噪声底下降，不允许上升
        // 这样当环境变安静时，噪声底可以逐步降低适应新环境
        float candidate = noise_floor_alpha_ * noise_floor_ +
                          (1.0f - noise_floor_alpha_) * rms;

        if (candidate < noise_floor_) {
            noise_floor_ = candidate;

            // 噪声底不能低于绝对阈值
            if (noise_floor_ < energy_threshold_) {
                noise_floor_ = energy_threshold_;
            }
        }
        // candidate >= noise_floor_ 时不更新，避免语音帧拉高噪声底
    }
}

void VADDetector::log(LogLevel level, const std::string& message) const
{
    if (level < log_level_) return;

    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  now.time_since_epoch()).count();

    const char* level_str = "";
    switch (level) {
        case LogLevel::DEBUG:   level_str = "DEBUG"; break;
        case LogLevel::INFO:    level_str = "INFO";  break;
        case LogLevel::WARNING: level_str = "WARN";  break;
        case LogLevel::ERROR:   level_str = "ERROR"; break;
    }

    std::cout << "[VAD][" << ms << "][" << level_str << "] "
              << message << std::endl;
}

// ============================================================
// 模块级函数：pollVAD（从 main.cpp 迁移）
// ============================================================

VADPollResult pollVAD(
    AudioDevice& audio_dev,
    VADDetector& vad,
    std::vector<float>& out_buffer,
    std::vector<float>& residual_buffer)
{
    VADPollResult result;
    result.final_state = vad.getSpeechState();
    result.speech_confirmed = false;
    result.endpoint_detected = false;

    // 从环形缓冲区取出当前可用数据
    std::vector<float> chunk = audio_dev.fetchRecordedData();
    if (chunk.empty()) {
        return result;
    }

    // 拼接残留 + 新数据，确保帧对齐
    std::vector<float> combined;
    combined.reserve(residual_buffer.size() + chunk.size());
    combined.insert(combined.end(), residual_buffer.begin(), residual_buffer.end());
    combined.insert(combined.end(), chunk.begin(), chunk.end());

    // 累积到输出缓冲区（只累积新数据，不含残留）
    out_buffer.insert(out_buffer.end(), chunk.begin(), chunk.end());

    // 逐帧送入 VAD，追踪帧内事件
    const int frame_samples = vad.getFrameSamples();
    size_t offset = 0;

    while (offset + frame_samples <= combined.size()) {
        VADDetector::SpeechState prev = vad.getSpeechState();
        vad.processFrame(combined.data() + offset, frame_samples);
        VADDetector::SpeechState curr = vad.getSpeechState();

        if (prev != VADDetector::SpeechState::CONFIRMED &&
            curr == VADDetector::SpeechState::CONFIRMED) {
            result.speech_confirmed = true;
        }
        if (curr == VADDetector::SpeechState::ENDPOINT) {
            result.endpoint_detected = true;
        }

        result.final_state = curr;
        offset += frame_samples;
    }

    // 保留不足一帧的残留数据，下次 poll 继续使用
    residual_buffer.assign(combined.begin() + offset, combined.end());

    return result;
}

// ============================================================
// 模块级函数：detectBargeIn（从 main.cpp 迁移）
// ============================================================

bool detectBargeIn(
    AudioDevice& audio_dev,
    VADDetector& barge_in_vad,
    std::vector<float>& residual)
{
    std::vector<float> chunk = audio_dev.fetchRecordedData();
    if (chunk.empty()) return false;

    // 拼接残留 + 新数据
    std::vector<float> combined;
    combined.reserve(residual.size() + chunk.size());
    combined.insert(combined.end(), residual.begin(), residual.end());
    combined.insert(combined.end(), chunk.begin(), chunk.end());

    const int frame_samples = barge_in_vad.getFrameSamples();
    size_t offset = 0;

    while (offset + frame_samples <= combined.size()) {
        barge_in_vad.processFrame(combined.data() + offset, frame_samples);
        offset += frame_samples;

        // 使用打断专用确认阈值
        if (barge_in_vad.getSpeechState() == VADDetector::SpeechState::CONFIRMED) {
            // 保留未处理完的残留数据
            residual.assign(combined.begin() + offset, combined.end());
            return true;
        }
    }

    // 保留不足一帧的残留数据
    residual.assign(combined.begin() + offset, combined.end());
    return false;
}
