// VAD 探针：用与 voice_bot 相同的 SherpaOnnx VAD 配置回放 16kHz WAV，
// 验证 silero 模型/阈值链能否检出语音段。诊断工具，不参与默认构建。
//
// 用法: vad_probe <silero_vad.onnx> <16k mono PCM16 wav> [threshold]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>
#include <iostream>

#include "sherpa-onnx/c-api/c-api.h"

static std::vector<float> loadWav16k(const char* path, int* rate_out) {
    FILE* f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    uint8_t hdr[44];
    if (fread(hdr, 1, 44, f) != 44 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) {
        fprintf(stderr, "not a wav file\n"); exit(1);
    }
    int rate = 0; uint16_t bits = 0, ch = 0; bool have_fmt = false, have_data = false;
    long data_pos = 0, data_len = 0;
    while (!have_data) {
        uint8_t chunk[8];
        if (fread(chunk, 1, 8, f) != 8) break;
        uint32_t sz = *(uint32_t*)(chunk + 4);
        if (!memcmp(chunk, "fmt ", 4)) {
            uint8_t fmt[16];
            if (fread(fmt, 1, 16, f) != 16) break;
            ch   = *(uint16_t*)(fmt + 2);
            rate = *(int*)(fmt + 4);
            bits = *(uint16_t*)(fmt + 14);
            have_fmt = true;
            if (sz > 16) fseek(f, sz - 16, SEEK_CUR);
        } else if (!memcmp(chunk, "data", 4)) {
            data_pos = ftell(f);
            data_len = sz;
            have_data = true;
        } else {
            fseek(f, sz + (sz & 1), SEEK_CUR);
        }
    }
    if (!have_fmt || !have_data || bits != 16 || ch != 1) {
        fprintf(stderr, "need 16-bit mono wav, got bits=%u ch=%u\n", bits, ch); exit(1);
    }
    std::vector<int16_t> raw(data_len / 2);
    fseek(f, data_pos, SEEK_SET);
    if (fread(raw.data(), 2, raw.size(), f) != raw.size()) {
        fprintf(stderr, "wav truncated\n"); exit(1);
    }
    fclose(f);
    *rate_out = rate;
    std::vector<float> out(raw.size());
    for (size_t i = 0; i < raw.size(); i++) out[i] = raw[i] / 32768.0f;
    return out;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <silero.onnx> <16k wav> [threshold]\n", argv[0]);
        return 1;
    }
    float threshold = (argc > 3) ? atof(argv[3]) : 0.5f;

    int rate = 0;
    std::vector<float> samples = loadWav16k(argv[2], &rate);
    printf("wav loaded: %zu samples @ %d Hz, threshold=%.2f\n", samples.size(), rate, threshold);
    if (rate != 16000) {
        fprintf(stderr, "!! wav rate must be 16000, file is %d Hz\n", rate);
        return 1;
    }

    SherpaOnnxVadModelConfig config;
    memset(&config, 0, sizeof(config));
    config.silero_vad.model = argv[1];
    config.silero_vad.threshold = threshold;
    config.silero_vad.min_silence_duration = 0.3f;
    config.silero_vad.min_speech_duration = 0.1f;
    config.silero_vad.window_size = 512;
    config.silero_vad.max_speech_duration = 20.0f;
    config.sample_rate = 16000;
    config.num_threads = 1;
    config.provider = "cpu";

    const SherpaOnnxVoiceActivityDetector* vad =
        SherpaOnnxCreateVoiceActivityDetector(&config, 30.0f);
    if (!vad) { fprintf(stderr, "VAD create failed\n"); return 2; }
    printf("VAD created OK\n");

    // 与 voice_bot 相同：整段喂入
    SherpaOnnxVoiceActivityDetectorAcceptWaveform(vad, samples.data(), (int32_t)samples.size());
    SherpaOnnxVoiceActivityDetectorFlush(vad);

    int segments = 0;
    while (!SherpaOnnxVoiceActivityDetectorIsEmpty(vad)) {
        const SherpaOnnxSpeechSegment* seg =
            SherpaOnnxVoiceActivityDetectorFront(vad);
        printf("segment %d: start=%.2fs n=%d\n", ++segments,
               seg->start / 16000.0, seg->n);
        SherpaOnnxVoiceActivityDetectorPop(vad);
        SherpaOnnxFreeSpeechSegment(seg);
    }
    printf("RESULT: %d speech segment(s) detected in %.2fs audio\n",
           segments, samples.size() / 16000.0);
    return 0;
}
