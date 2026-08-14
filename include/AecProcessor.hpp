#pragma once

#include <vector>
#include <cstddef>

extern "C" {
#include "speex/speex_echo.h"
}

class AecProcessor {
public:
    AecProcessor();
    ~AecProcessor();

    AecProcessor(const AecProcessor&) = delete;
    AecProcessor& operator=(const AecProcessor&) = delete;

    bool init(int sample_rate, int frame_samples, int tail_ms = 128);
    bool isReady() const { return echo_state_ != nullptr; }

    void processFrame(const float* near_end, const float* far_end, float* output);

    void reset();

private:
    SpeexEchoState* echo_state_ = nullptr;
    int sample_rate_ = 16000;
    int frame_samples_ = 480;

    std::vector<spx_int16_t> near_buf_;
    std::vector<spx_int16_t> far_buf_;
    std::vector<spx_int16_t> out_buf_;
};
