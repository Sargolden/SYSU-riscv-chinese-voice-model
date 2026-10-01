#include "AudioDevice.hpp"
#include "VadSettings.hpp"
#include "WavIO.hpp"
#include <chrono>
#include <csignal>
#include <iomanip>
#include <iostream>

static volatile std::sig_atomic_t stopped = 0;
static void stop(int) { stopped = 1; }

// Continuous capture using the real AudioDevice/VAD, without ASR/LLM/TTS.
int main(int argc, char** argv) try {
    if ((argc != 5 && argc != 6) || std::string(argv[1]) != "--config" ||
        (argc == 6 && std::string(argv[5]) != "--record-only")) {
        std::cerr << "Usage: vad_capture --config <ini> <seconds:1..120> <new-output.wav> [--record-only]\n";
        return 1;
    }
    size_t parsed = 0;
    const int seconds = std::stoi(argv[3], &parsed);
    if (parsed != std::string(argv[3]).size() || seconds < 1 || seconds > 120)
        throw std::runtime_error("seconds must be an integer in 1..120");
    const bool recordOnly = argc == 6;
    if (std::ifstream(argv[4]).good()) throw std::runtime_error("output WAV exists; choose a new name");
    IniParser ini;
    if (!ini.load(argv[2])) throw std::runtime_error("cannot read config");
    VadSettings settings; settings.load(ini);
    SileroVAD vad;
    if (!recordOnly && !settings.init(vad)) throw std::runtime_error("VAD initialization failed");
    const auto device = ini.get("audio", "capture_device", "default");
    AudioDeviceConfig audioConfig;
    audioConfig.capture_device_name = device.c_str(); audioConfig.capture_only = true;
    AudioDevice audio(audioConfig);
    wav::Capture capture(size_t(seconds) * 16000);
    std::signal(SIGINT, stop); std::signal(SIGTERM, stop);
    if (!audio.startRecording()) throw std::runtime_error("capture start failed");
    std::cout << std::fixed << std::setprecision(6);
    std::cout << "CAPTURE_BEGIN seconds=" << seconds << " device=" << device << " record_only=" << recordOnly << '\n';
    const auto begin = std::chrono::steady_clock::now();
    auto nextReport = begin + std::chrono::seconds(1);
    int segments = 0;
    size_t fed = 0, levelN = 0;
    double inferenceSeconds = 0, sumSquares = 0, peak = 0;
    bool previousDetected = false;
    std::string failure;
    auto drain = [&] {
        while (!vad.isEmpty()) {
            const auto seg = vad.front();
            std::cout << "SEGMENT index=" << ++segments << " start=" << seg.start / 16000.0
                      << " duration=" << seg.samples.size() / 16000.0 << '\n';
            vad.pop();
        }
    };
    try {
        while (!stopped && capture.size() < size_t(seconds) * 16000 &&
               std::chrono::steady_clock::now() - begin < std::chrono::seconds(seconds + 2)) {
            if (audio.processInput() == 2) break;
            const auto chunk = audio.fetchRecordedData();
            const size_t n = std::min(chunk.size(), size_t(seconds) * 16000 - capture.size());
            capture.append(chunk.data(), n);
            for (size_t i = 0; i < n; ++i) {
                if (std::isfinite(chunk[i])) { sumSquares += double(chunk[i]) * chunk[i]; peak = std::max(peak, std::abs(double(chunk[i]))); ++levelN; }
            }
            if (!recordOnly && n) {
                const auto t = std::chrono::steady_clock::now();
                vad.acceptWaveform(chunk.data(), static_cast<int32_t>(n)); fed += n;
                inferenceSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
                const bool detected = vad.isDetected();
                if (detected != previousDetected) {
                    std::cout << "STATE input_end=" << fed / 16000.0 << " detected=" << detected << '\n';
                    previousDetected = detected;
                }
                drain();
            }
            if (std::chrono::steady_clock::now() >= nextReport) {
                const auto s = audio.captureStats();
                std::cout << "STATS input=" << s.input << " written=" << s.written << " read=" << s.read
                          << " dropped=" << s.dropped << " errors=" << s.errors << " high_water=" << s.high_water
                          << " rms_dbfs=" << 20 * std::log10(std::sqrt(sumSquares / std::max<size_t>(1, levelN)) + 1e-12)
                          << " peak=" << peak << " inference_seconds=" << inferenceSeconds << std::endl;
                sumSquares = 0; levelN = 0; peak = 0;
                nextReport = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!recordOnly) {
            const auto t = std::chrono::steady_clock::now(); vad.flush();
            inferenceSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
            drain();
        }
    } catch (const std::exception& e) { failure = e.what(); }
    if (!audio.stopRecording() && failure.empty()) failure = "capture stop failed";
    capture.save(argv[4]); // Preserve input even after inference failure.
    const auto s = audio.captureStats();
    if (!capture.size() && failure.empty()) failure = "no audio captured";
    if ((s.dropped || s.errors || capture.nonfinite()) && failure.empty()) failure = "capture data loss/error/nonfinite samples";
    if (!stopped && capture.size() < size_t(seconds) * 16000 && failure.empty()) failure = "capture incomplete (timeout or ESC)";
    std::cout << "RESULT status=" << (failure.empty() ? (stopped ? "interrupted" : "ok") : "error")
              << " samples=" << capture.size() << " segments=" << segments
              << " input=" << s.input << " written=" << s.written << " read=" << s.read
              << " dropped=" << s.dropped << " errors=" << s.errors << " high_water=" << s.high_water
              << " nonfinite=" << capture.nonfinite() << " clipped=" << capture.clipped()
              << " rtf=" << (fed ? inferenceSeconds / (fed / 16000.0) : 0) << " wav=" << argv[4] << '\n';
    if (!failure.empty()) { std::cerr << "ERROR " << failure << '\n'; return 2; }
    return stopped ? 130 : 0;
} catch (const std::exception& e) {
    std::cerr << "RESULT status=error message=" << e.what() << '\n'; return 2;
}
