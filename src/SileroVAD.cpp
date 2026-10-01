#include "SileroVAD.hpp"
#include <cstring>
#include <exception>
#include <iostream>
#include <cmath>
#include <stdexcept>

SileroVAD::SileroVAD() {}

SileroVAD::~SileroVAD() {
    if (vad_) {
        SherpaOnnxDestroyVoiceActivityDetector(vad_);
        vad_ = nullptr;
    }
}

bool SileroVAD::init(const std::string& model_path,
                     float threshold,
                     float min_silence_duration,
                     float min_speech_duration,
                     float max_speech_duration,
                     int32_t window_size,
                     const std::string& provider, int32_t num_threads) {
    if (model_path.empty() || !std::isfinite(threshold) || threshold <= 0 || threshold >= 1 ||
        !std::isfinite(min_silence_duration) || min_silence_duration <= 0 ||
        !std::isfinite(min_speech_duration) || min_speech_duration <= 0 ||
        !std::isfinite(max_speech_duration) || max_speech_duration <= min_speech_duration ||
        max_speech_duration + min_silence_duration >= 29 || num_threads < 1 || num_threads > 64 ||
        (window_size != 512 && window_size != 1024 && window_size != 1536)) {
        throw std::invalid_argument("Invalid VAD configuration (durations must fit 30s buffer)");
    }
    if (vad_) { SherpaOnnxDestroyVoiceActivityDetector(vad_); vad_ = nullptr; }
    SherpaOnnxVadModelConfig config;
    memset(&config, 0, sizeof(config));

    config.silero_vad.model = model_path.c_str();
    config.silero_vad.threshold = threshold;
    config.silero_vad.min_silence_duration = min_silence_duration;
    config.silero_vad.min_speech_duration = min_speech_duration;
    config.silero_vad.max_speech_duration = max_speech_duration;
    config.silero_vad.window_size = window_size;

    config.sample_rate = 16000;
    config.num_threads = num_threads;
    config.provider = provider.c_str();
    config.debug = 0;

    float buffer_size_seconds = 30.0f;
    vad_ = SherpaOnnxCreateVoiceActivityDetector(&config, buffer_size_seconds);
    if (!vad_) {
        std::cerr << "[SileroVAD] 模型加载失败: " << model_path << std::endl;
        return false;
    }

    std::cout << "[SileroVAD] 模型加载成功 | threshold=" << threshold
              << " | min_silence=" << min_silence_duration << "s"
              << " | min_speech=" << min_speech_duration << "s"
              << " | window=" << window_size
              << " | provider=" << provider
              << " | threads=" << num_threads << " | model=" << model_path
              << std::endl;
    return true;
}

void SileroVAD::acceptWaveform(const float* samples, int32_t n) {
    if (!vad_) throw std::runtime_error("VAD is not initialized");
    if (n < 0 || (n > 0 && !samples)) throw std::invalid_argument("Invalid VAD input");
    for (int32_t i = 0; i < n; ++i)
        if (!std::isfinite(samples[i])) throw std::runtime_error("Non-finite sample in VAD input");
    // Propagate inference failure to the executable: it must not masquerade as silence.
    if (n) SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad_, samples, n);
}

bool SileroVAD::isEmpty() const {
    if (!vad_) return true;
    return SherpaOnnxVoiceActivityDetectorEmpty(vad_) != 0;
}

bool SileroVAD::isDetected() const {
    if (!vad_) return false;
    return SherpaOnnxVoiceActivityDetectorDetected(vad_) != 0;
}

SileroVAD::Segment SileroVAD::front() const {
    Segment seg;
    if (!vad_) return seg;

    const SherpaOnnxSpeechSegment* s = SherpaOnnxVoiceActivityDetectorFront(vad_);
    if (s && s->samples && s->n > 0) {
        seg.samples.assign(s->samples, s->samples + s->n);
        seg.start = s->start;
    }
    SherpaOnnxDestroySpeechSegment(s);
    return seg;
}

void SileroVAD::pop() {
    if (!vad_) return;
    SherpaOnnxVoiceActivityDetectorPop(vad_);
}

void SileroVAD::clear() {
    if (!vad_) return;
    SherpaOnnxVoiceActivityDetectorClear(vad_);
}

void SileroVAD::reset() {
    if (!vad_) return;
    SherpaOnnxVoiceActivityDetectorReset(vad_);
}

void SileroVAD::flush() {
    if (!vad_) return;
    SherpaOnnxVoiceActivityDetectorFlush(vad_);
}
