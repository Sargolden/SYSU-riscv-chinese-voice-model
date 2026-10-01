#include "VadSettings.hpp"
#include "WavIO.hpp"
#include <chrono>
#include <iostream>
#include <iomanip>

int main(int argc, char** argv) try {
    if (argc != 4 || std::string(argv[1]) != "--config") {
        std::cerr << "Usage: vad_probe --config <ini> <16k-mono-pcm16.wav>\n";
        return 1;
    }
    IniParser ini;
    if (!ini.load(argv[2])) throw std::runtime_error("cannot read config");
    VadSettings settings; settings.load(ini);
    const auto samples = wav::read16kMono(argv[3]);
    SileroVAD vad;
    if (!settings.init(vad)) throw std::runtime_error("VAD initialization failed");
    std::cout << std::fixed << std::setprecision(6);
    std::cout << "INPUT samples=" << samples.size() << " rate=16000 file=" << argv[3] << '\n';
    int segments = 0;
    double inferenceSeconds = 0;
    bool previousDetected = false;
    auto drain = [&] {
        while (!vad.isEmpty()) {
            const auto segment = vad.front();
            if (segment.samples.empty()) throw std::runtime_error("empty VAD segment");
            std::cout << "SEGMENT index=" << ++segments << " start=" << segment.start / 16000.0
                      << " duration=" << segment.samples.size() / 16000.0 << '\n';
            vad.pop();
        }
    };
    for (size_t offset = 0; offset < samples.size(); offset += 512) {
        const auto n = std::min<size_t>(512, samples.size() - offset);
        const auto start = std::chrono::steady_clock::now();
        vad.acceptWaveform(samples.data() + offset, static_cast<int32_t>(n));
        inferenceSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const bool detected = vad.isDetected();
        if (detected != previousDetected) {
            std::cout << "STATE input_end=" << (offset + n) / 16000.0 << " detected=" << detected << '\n';
            previousDetected = detected;
        }
        drain();
    }
    const auto flushStart = std::chrono::steady_clock::now();
    vad.flush();
    inferenceSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - flushStart).count();
    drain();
    std::cout << "RESULT status=ok segments=" << segments << " audio_seconds=" << samples.size() / 16000.0
              << " inference_seconds=" << inferenceSeconds
              << " rtf=" << inferenceSeconds / (samples.size() / 16000.0) << '\n';
    return 0; // Zero segments is valid; inference errors exit 2.
} catch (const std::exception& e) {
    std::cerr << "RESULT status=error message=" << e.what() << '\n';
    return 2;
}
