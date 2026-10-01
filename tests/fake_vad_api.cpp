// Test double for control flow / error propagation only. NOT a speech model.
#include "sherpa-onnx/c-api/c-api.h"
#include <cstdlib>
#include <stdexcept>
struct SherpaOnnxVoiceActivityDetector {};
extern "C" {
const SherpaOnnxVoiceActivityDetector* SherpaOnnxCreateVoiceActivityDetector(const SherpaOnnxVadModelConfig*, float) {
    return new SherpaOnnxVoiceActivityDetector;
}
void SherpaOnnxDestroyVoiceActivityDetector(const SherpaOnnxVoiceActivityDetector* p) { delete p; }
void SherpaOnnxVoiceActivityDetectorAcceptWaveform(const SherpaOnnxVoiceActivityDetector*, const float*, int32_t n) {
    if (n > 512) throw std::runtime_error("probe must stream input in chunks <=512");
    if (std::getenv("TEST_VAD_THROW")) throw std::runtime_error("injected inference error");
}
int32_t SherpaOnnxVoiceActivityDetectorEmpty(const SherpaOnnxVoiceActivityDetector*) { return 1; }
int32_t SherpaOnnxVoiceActivityDetectorDetected(const SherpaOnnxVoiceActivityDetector*) { return 0; }
void SherpaOnnxVoiceActivityDetectorPop(const SherpaOnnxVoiceActivityDetector*) {}
void SherpaOnnxVoiceActivityDetectorClear(const SherpaOnnxVoiceActivityDetector*) {}
void SherpaOnnxVoiceActivityDetectorReset(const SherpaOnnxVoiceActivityDetector*) {}
void SherpaOnnxVoiceActivityDetectorFlush(const SherpaOnnxVoiceActivityDetector*) {}
const SherpaOnnxSpeechSegment* SherpaOnnxVoiceActivityDetectorFront(const SherpaOnnxVoiceActivityDetector*) { return nullptr; }
void SherpaOnnxDestroySpeechSegment(const SherpaOnnxSpeechSegment*) {}
}
