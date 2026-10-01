#pragma once
#include "IniParser.hpp"
#include "SileroVAD.hpp"
#include <stdexcept>

// Same defaults as voice_bot; paths keep the historical process-CWD semantics.
struct VadSettings {
    std::string model = "../models/silero_vad.onnx", provider = "cpu";
    float threshold = .5f, minSilence = .3f, minSpeech = .1f, maxSpeech = 20.f;
    int window = 512, threads = 2;
    void load(const IniParser& ini) {
        model = ini.get("vad", "model", model);
        provider = ini.get("vad", "provider", provider);
        threshold = ini.getFloat("vad", "threshold", threshold);
        minSilence = ini.getFloat("vad", "min_silence", minSilence);
        minSpeech = ini.getFloat("vad", "min_speech", minSpeech);
        maxSpeech = ini.getFloat("vad", "max_speech", maxSpeech);
        window = ini.getInt("vad", "window_size", window);
        threads = ini.getInt("vad", "threads", threads);
    }
    bool init(SileroVAD& vad) const {
        return vad.init(model, threshold, minSilence, minSpeech, maxSpeech, window, provider, threads);
    }
};
