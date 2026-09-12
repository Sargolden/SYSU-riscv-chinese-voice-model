#include "SileroVAD.hpp"
#include <cstring>
#include <exception>
#include <iostream>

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
                     const std::string& provider) {
    SherpaOnnxVadModelConfig config;
    memset(&config, 0, sizeof(config));

    config.silero_vad.model = model_path.c_str();
    config.silero_vad.threshold = threshold;
    config.silero_vad.min_silence_duration = min_silence_duration;
    config.silero_vad.min_speech_duration = min_speech_duration;
    config.silero_vad.max_speech_duration = max_speech_duration;
    config.silero_vad.window_size = window_size;

    config.sample_rate = 16000;
    config.num_threads = 2;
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
              << std::endl;
    return true;
}

void SileroVAD::acceptWaveform(const float* samples, int32_t n) {
    if (!vad_ || !samples || n <= 0) return;
    try {
        // EP 算子错误可能以 Ort::Exception 穿过 C API，接住防止 terminate 进程
        SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad_, samples, n);
    } catch (const std::exception& e) {
        std::cerr << "[SileroVAD] 推理异常(可能为 EP 算子错误): " << e.what() << std::endl;
    }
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
