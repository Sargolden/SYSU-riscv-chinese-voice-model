#include "AecProcessor.hpp"

#include <cmath>
#include <algorithm>
#include <iostream>

AecProcessor::AecProcessor() {}

AecProcessor::~AecProcessor() {
    if (echo_state_) {
        speex_echo_state_destroy(echo_state_);
        echo_state_ = nullptr;
    }
}

bool AecProcessor::init(int sample_rate, int frame_samples, int tail_ms) {
    sample_rate_ = sample_rate;
    frame_samples_ = frame_samples;

    int filter_length = sample_rate_ * tail_ms / 1000;

    echo_state_ = speex_echo_state_init(frame_samples_, filter_length);
    if (!echo_state_) {
        std::cerr << "[AEC] speex_echo_state_init failed" << std::endl;
        return false;
    }

    int sr = sample_rate_;
    speex_echo_ctl(echo_state_, SPEEX_ECHO_SET_SAMPLING_RATE, &sr);

    near_buf_.resize(frame_samples_);
    far_buf_.resize(frame_samples_);
    out_buf_.resize(frame_samples_);

    std::cout << "[AEC] initialized | rate=" << sample_rate_
              << " | frame=" << frame_samples_ << " samples"
              << " | tail=" << tail_ms << "ms (" << filter_length << " samples)"
              << std::endl;
    return true;
}

void AecProcessor::processFrame(const float* near_end, const float* far_end, float* output) {
    if (!echo_state_ || !near_end || !far_end || !output) return;

    static const float MAX_VAL = 32767.0f;
    for (int i = 0; i < frame_samples_; ++i) {
        float n = std::max(-1.0f, std::min(1.0f, near_end[i]));
        float f = std::max(-1.0f, std::min(1.0f, far_end[i]));
        near_buf_[i] = static_cast<spx_int16_t>(n * MAX_VAL);
        far_buf_[i]  = static_cast<spx_int16_t>(f * MAX_VAL);
    }

    speex_echo_cancellation(echo_state_, near_buf_.data(), far_buf_.data(), out_buf_.data());

    for (int i = 0; i < frame_samples_; ++i) {
        output[i] = static_cast<float>(out_buf_[i]) / INT16_MAX;
    }
}

void AecProcessor::reset() {
    if (echo_state_) {
        speex_echo_state_reset(echo_state_);
    }
}
