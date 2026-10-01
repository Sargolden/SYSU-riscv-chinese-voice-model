#include "FarEndRefBuffer.hpp"

#include <algorithm>
#include <iostream>

FarEndRefBuffer::FarEndRefBuffer() {
    buffer_.reserve(target_rate_ * 4);
}

void FarEndRefBuffer::push(const std::vector<float>& tts_output, int tts_sample_rate) {
    if (tts_output.empty() || tts_sample_rate <= 0) return;
    tts_rate_ = tts_sample_rate;

    std::vector<float> resampled = resample(tts_output, tts_rate_, target_rate_);

    std::lock_guard<std::mutex> lk(mtx_);
    buffer_.insert(buffer_.end(), resampled.begin(), resampled.end());

    const size_t max_size = target_rate_ * 4;
    if (buffer_.size() > max_size) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + (buffer_.size() - max_size));
    }
}

bool FarEndRefBuffer::fetchFrames(float* output, int frame_samples) {
    std::lock_guard<std::mutex> lk(mtx_);

    if (static_cast<int>(buffer_.size()) < frame_samples) {
        std::fill(output, output + frame_samples, 0.0f);
        return false;
    }

    std::copy(buffer_.begin(), buffer_.begin() + frame_samples, output);
    buffer_.erase(buffer_.begin(), buffer_.begin() + frame_samples);
    return true;
}

void FarEndRefBuffer::clear() {
    std::lock_guard<std::mutex> lk(mtx_);
    buffer_.clear();
}

bool FarEndRefBuffer::hasData() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return !buffer_.empty();
}

std::vector<float> FarEndRefBuffer::resample(const std::vector<float>& in, int in_rate, int out_rate) {
    if (in.empty() || in_rate <= 0 || out_rate <= 0 || in_rate == out_rate)
        return in;

    double ratio = static_cast<double>(out_rate) / in_rate;
    size_t out_size = static_cast<size_t>(in.size() * ratio);
    std::vector<float> out;
    out.reserve(out_size);

    for (size_t i = 0; i < out_size; ++i) {
        double src_pos = static_cast<double>(i) / ratio;
        size_t idx = static_cast<size_t>(src_pos);
        double frac = src_pos - idx;

        if (idx + 1 < in.size()) {
            out.push_back(static_cast<float>(in[idx] * (1.0 - frac) + in[idx + 1] * frac));
        } else if (idx < in.size()) {
            out.push_back(in[idx]);
        } else {
            out.push_back(0.0f);
        }
    }
    return out;
}
