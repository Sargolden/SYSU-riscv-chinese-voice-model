#pragma once

#include <vector>
#include <cstddef>
#include <mutex>

class FarEndRefBuffer {
public:
    FarEndRefBuffer();

    void push(const std::vector<float>& tts_output, int tts_sample_rate);
    bool fetchFrames(float* output, int frame_samples);
    void clear();
    bool hasData() const;

    void setTargetRate(int rate) { target_rate_ = rate; }

private:
    std::vector<float> buffer_;
    mutable std::mutex mtx_;
    int target_rate_ = 16000;
    int tts_rate_ = 44100;

    static std::vector<float> resample(const std::vector<float>& in, int in_rate, int out_rate);
};
