// ASR RTF 基准工具（诊断工具，不参与默认构建）
//
// 用途：与 tts_bench 对应，答辩前对最终库复测 ASR RTF。
// 配置与 src/ASR.cpp load_model 完全一致（SenseVoice int8 / language=zh /
// ITN on / provider），用固定 wav 反复解码计时，输入可复现。
// 默认输入为模型自带 test_wavs/zh.wav，也会打印识别文本便于核对正确性。
//
// 用法:
//   asr_bench <model_dir> [num_threads] [provider] [rounds] [wav]
//   默认: threads=4 provider=cpu rounds=3 wav=<model_dir>/test_wavs/zh.wav
//
// 构建（EXCLUDE_FROM_ALL，需显式指定目标）:
//   cmake --build build --target asr_bench          # x86
//   cmake --build build_riscv --target asr_bench    # 交叉（板卡）
//
// 输出（stdout，纯数据行便于脚本解析）:
//   [asr_bench] load 1.23s | provider=cpu threads=4
//   [asr_bench] 音频: zh.wav | 时长 4.20s | 16000Hz
//   [asr_bench] 第1轮 | 识别 800ms | 音频 4.20s | RTF=0.190 | 文本=...
//   [asr_bench] 汇总 | n=3 | RTF均值=0.190 最小=0.180 最大=0.200
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>

#include "sherpa-onnx/c-api/c-api.h"

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "用法: asr_bench <model_dir> [num_threads=4] [provider=cpu] [rounds=3] [wav=<model_dir>/test_wavs/zh.wav]\n";
        return 1;
    }
    const std::string model_dir = argv[1];
    const int num_threads = (argc > 2) ? std::atoi(argv[2]) : 4;
    const std::string provider = (argc > 3) ? argv[3] : "cpu";
    const int rounds = (argc > 4) ? std::atoi(argv[4]) : 3;
    const std::string wav_path =
        (argc > 5) ? argv[5] : model_dir + "/test_wavs/zh.wav";

    // 与 src/ASR.cpp load_model 一致的配置
    SherpaOnnxOfflineRecognizerConfig config;
    memset(&config, 0, sizeof(config));
    const std::string model_path  = model_dir + "/model.int8.onnx";
    const std::string tokens_path = model_dir + "/tokens.txt";
    config.model_config.debug = 0;
    config.model_config.num_threads = num_threads;
    config.model_config.provider = provider.c_str();
    config.model_config.tokens = tokens_path.c_str();
    config.model_config.model_type = "";  // 空 = 自动检测
    config.model_config.sense_voice.model = model_path.c_str();
    config.model_config.sense_voice.language = "zh";
    config.model_config.sense_voice.use_itn = 1;

    const auto t0 = std::chrono::steady_clock::now();
    const SherpaOnnxOfflineRecognizer* recognizer =
        SherpaOnnxCreateOfflineRecognizer(&config);
    const auto t1 = std::chrono::steady_clock::now();
    if (!recognizer) {
        std::cerr << "[asr_bench] 模型加载失败: " << model_dir << "\n";
        return 1;
    }
    std::cout << "[asr_bench] load "
              << std::chrono::duration<double>(t1 - t0).count()
              << "s | provider=" << provider << " threads=" << num_threads << "\n";

    const SherpaOnnxWave* wave = SherpaOnnxReadWave(wav_path.c_str());
    if (!wave) {
        std::cerr << "[asr_bench] 读取音频失败: " << wav_path << "\n";
        SherpaOnnxDestroyOfflineRecognizer(recognizer);
        return 1;
    }
    if (wave->sample_rate != 16000) {
        std::cerr << "[asr_bench] 警告: 音频采样率 " << wave->sample_rate
                  << "Hz，SenseVoice 期望 16000Hz，结果可能不可比\n";
    }
    const double audio_s = static_cast<double>(wave->num_samples) / wave->sample_rate;
    std::cout << "[asr_bench] 音频: " << wav_path
              << " | 时长 " << audio_s << "s"
              << " | " << wave->sample_rate << "Hz\n";

    double rtf_sum = 0.0, rtf_min = 1e9, rtf_max = 0.0;
    int n = 0;
    for (int r = 0; r < rounds; ++r) {
        const SherpaOnnxOfflineStream* stream =
            SherpaOnnxCreateOfflineStream(recognizer);
        if (!stream) {
            std::cerr << "[asr_bench] 第" << (r + 1) << "轮 创建流失败，跳过\n";
            continue;
        }
        SherpaOnnxAcceptWaveformOffline(stream, wave->sample_rate,
                                        wave->samples, wave->num_samples);

        const auto s0 = std::chrono::steady_clock::now();
        SherpaOnnxDecodeOfflineStream(recognizer, stream);
        const auto s1 = std::chrono::steady_clock::now();

        const SherpaOnnxOfflineRecognizerResult* result =
            SherpaOnnxGetOfflineStreamResult(stream);
        const std::string text =
            (result && result->text) ? result->text : "";

        const double decode_s = std::chrono::duration<double>(s1 - s0).count();
        const double rtf = (audio_s > 0) ? decode_s / audio_s : 0.0;
        std::cout << "[asr_bench] 第" << (r + 1) << "轮"
                  << " | 识别 " << static_cast<int>(decode_s * 1000) << "ms"
                  << " | 音频 " << audio_s << "s"
                  << " | RTF=" << rtf
                  << " | 文本=" << text << "\n";
        rtf_sum += rtf;
        if (rtf < rtf_min) rtf_min = rtf;
        if (rtf > rtf_max) rtf_max = rtf;
        ++n;

        if (result) SherpaOnnxDestroyOfflineRecognizerResult(result);
        SherpaOnnxDestroyOfflineStream(stream);
    }

    if (n > 0) {
        std::cout << "[asr_bench] 汇总 | n=" << n
                  << " | RTF均值=" << (rtf_sum / n)
                  << " 最小=" << rtf_min
                  << " 最大=" << rtf_max << "\n";
    }
    SherpaOnnxFreeWave(wave);
    SherpaOnnxDestroyOfflineRecognizer(recognizer);
    return 0;
}
