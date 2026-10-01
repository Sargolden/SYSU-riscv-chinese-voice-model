// TTS RTF 基准工具（诊断工具，不参与默认构建）
//
// 用途：2026-09-12 精简化删除 --test-tts 后，答辩前对最终库复测 TTS RTF。
// 配置与 src/TTS.cpp load_model_impl 完全一致（VITS 超参 / rule_fsts /
// max_num_sentences=1 / provider），逐句计时合成，输出 RTF。
//
// 用法:
//   tts_bench <model_dir> [num_threads] [provider] [rounds]
//   默认: threads=4 provider=cpu rounds=3（每轮 3 句：短/中/长）
//
// 构建（EXCLUDE_FROM_ALL，需显式指定目标）:
//   cmake --build build --target tts_bench          # x86
//   cmake --build build_riscv --target tts_bench    # 交叉（板卡）
//
// 输出（stdout，纯数据行便于脚本解析）:
//   [tts_bench] load 12.34s | provider=cpu threads=4
//   [tts_bench] 第1轮 句1 | 合成 234ms | 音频 1.23s | RTF=0.190 | 文本=...
//   [tts_bench] 汇总 | n=9 | RTF均值=0.350 最小=0.180 最大=0.500
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "sherpa-onnx/c-api/c-api.h"

int main(int argc, char* argv[]) {
    if (argc < 2) {
        std::cerr << "用法: tts_bench <model_dir> [num_threads=4] [provider=cpu] [rounds=3]\n";
        return 1;
    }
    const std::string model_dir = argv[1];
    const int num_threads = (argc > 2) ? std::atoi(argv[2]) : 4;
    const std::string provider = (argc > 3) ? argv[3] : "cpu";
    const int rounds = (argc > 4) ? std::atoi(argv[4]) : 3;

    // 与 src/TTS.cpp load_model_impl 一致的配置
    SherpaOnnxOfflineTtsConfig config;
    memset(&config, 0, sizeof(config));
    const std::string vits_model   = model_dir + "/model.onnx";
    const std::string vits_lexicon = model_dir + "/lexicon.txt";
    const std::string vits_tokens  = model_dir + "/tokens.txt";
    config.model.vits.model    = vits_model.c_str();
    config.model.vits.lexicon  = vits_lexicon.c_str();
    config.model.vits.tokens   = vits_tokens.c_str();
    config.model.vits.data_dir = "";
    config.model.vits.noise_scale   = 0.667f;
    config.model.vits.noise_scale_w = 0.8f;
    config.model.vits.length_scale  = 1.0f;
    config.model.num_threads = num_threads;
    config.model.debug = 0;
    config.model.provider = provider.c_str();
    const std::string rule_fsts = model_dir + "/phone.fst,"
                                + model_dir + "/date.fst,"
                                + model_dir + "/number.fst";
    config.rule_fsts = rule_fsts.c_str();
    config.max_num_sentences = 1;

    const auto t0 = std::chrono::steady_clock::now();
    const SherpaOnnxOfflineTts* tts = SherpaOnnxCreateOfflineTts(&config);
    const auto t1 = std::chrono::steady_clock::now();
    if (!tts) {
        std::cerr << "[tts_bench] 模型加载失败: " << model_dir << "\n";
        return 1;
    }
    std::cout << "[tts_bench] load "
              << std::chrono::duration<double>(t1 - t0).count()
              << "s | provider=" << provider << " threads=" << num_threads << "\n";

    const std::vector<std::string> sentences = {
        "你好。",                                                  // 短句（首响关键路径）
        "今天天气不错，适合出去走走。",                            // 中句
        "中山大学由孙中山先生创办，是国家双一流建设高校。",        // 长句
    };

    double rtf_sum = 0.0, rtf_min = 1e9, rtf_max = 0.0;
    int n = 0;
    for (int r = 0; r < rounds; ++r) {
        for (size_t i = 0; i < sentences.size(); ++i) {
            const auto s0 = std::chrono::steady_clock::now();
            const SherpaOnnxGeneratedAudio* audio =
                SherpaOnnxOfflineTtsGenerate(tts, sentences[i].c_str(), 12, 1.0f);
            const auto s1 = std::chrono::steady_clock::now();
            if (!audio) {
                std::cerr << "[tts_bench] 第" << (r + 1) << "轮 句" << (i + 1)
                          << " 合成失败，跳过\n";
                continue;
            }
            const double synth_s = std::chrono::duration<double>(s1 - s0).count();
            const double audio_s = (audio->sample_rate > 0)
                ? static_cast<double>(audio->n) / audio->sample_rate : 0.0;
            const double rtf = (audio_s > 0) ? synth_s / audio_s : 0.0;
            std::cout << "[tts_bench] 第" << (r + 1) << "轮 句" << (i + 1)
                      << " | 合成 " << static_cast<int>(synth_s * 1000) << "ms"
                      << " | 音频 " << audio_s << "s"
                      << " | RTF=" << rtf
                      << " | 文本=" << sentences[i] << "\n";
            rtf_sum += rtf;
            if (rtf < rtf_min) rtf_min = rtf;
            if (rtf > rtf_max) rtf_max = rtf;
            ++n;
            SherpaOnnxDestroyOfflineTtsGeneratedAudio(audio);
        }
    }

    if (n > 0) {
        std::cout << "[tts_bench] 汇总 | n=" << n
                  << " | RTF均值=" << (rtf_sum / n)
                  << " 最小=" << rtf_min
                  << " 最大=" << rtf_max << "\n";
    }
    SherpaOnnxDestroyOfflineTts(tts);
    return 0;
}
