#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>
#include <atomic>
#include <csignal>
#include <fstream>
#include <cstdint>
#include <pthread.h>
#include "AudioDevice_v2.1.hpp"
#include "SileroVAD.hpp"
#include "ASR.hpp"
#include "LLM.hpp"
#include "TTS.hpp"
#include "Timer.hpp"
#include "IniParser.hpp"
#include "ThreadAffinity.hpp"
#include "AecProcessor.hpp"
#include "FarEndRefBuffer.hpp"

// Ctrl+C / SIGTERM 终止标志：仅置标志位，由主循环安全退出后打印计时报告
static volatile std::sig_atomic_t g_user_stop = 0;
static void onSignal(int) { g_user_stop = 1; }

enum class TestState {
    IDLE,
    RECORDING,
    GENERATING,
    PLAYBACK
};

// 状态名（用于按状态计时）
static const char* stateName(TestState s) {
    switch (s) {
        case TestState::IDLE:        return "STATE:IDLE";
        case TestState::RECORDING:   return "STATE:RECORDING";
        case TestState::GENERATING:  return "STATE:GENERATING";
        case TestState::PLAYBACK:    return "STATE:PLAYBACK";
    }
    return "STATE:?";
}

/**
 * @brief 运行模式
 *
 * MANUAL : 手动模式，按住空格录音，松开结束（原始行为）
 * VAD    : VAD 模式，自动检测语音起止
 */
enum class RunMode {
    MANUAL,
    VAD
};

/** @brief 判断识别文本是否值得进入 LLM 轮 */
static bool isValidQuery(const std::string& text) {
    return !text.empty() && text.length() >= 3;
}

/** @brief 统计 UTF-8 码点数（中文一字一码点），用于首句提前切分的长度判定 */
static size_t utf8Len(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++n;  // 非 UTF-8 续字节即为码点起始
    }
    return n;
}

/**
 * @brief 读取 WAV 文件（PCM 16bit / float32，mono 或 stereo），返回 float32 采样
 * @return true 读取成功
 */
static bool readWavFile(const std::string& path, std::vector<float>& samples, int& sample_rate) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;

    char hdr[12];
    f.read(hdr, 12);
    if (f.gcount() < 12) return false;
    if (std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0) return false;

    // 读 fmt chunk（大小动态，兼容 fmt 扩展）
    char fmt_hdr[8];
    f.read(fmt_hdr, 8);
    if (f.gcount() < 8 || std::memcmp(fmt_hdr, "fmt ", 4) != 0) return false;
    uint32_t fmt_size;
    std::memcpy(&fmt_size, fmt_hdr + 4, 4);
    std::vector<char> fmt(fmt_size);
    f.read(fmt.data(), fmt_size);
    if (f.gcount() < (std::streamsize)fmt_size) return false;

    uint16_t audio_format, channels, bits;
    uint32_t sr;
    std::memcpy(&audio_format, fmt.data(), 2);
    std::memcpy(&channels, fmt.data() + 2, 2);
    std::memcpy(&sr, fmt.data() + 4, 4);
    std::memcpy(&bits, fmt.data() + 14, 2);

    // fmt 块尾对齐到 2 字节
    if (fmt_size % 2) f.seekg(1, std::ios::cur);

    // 跳过到 data 块
    char chunk[8];
    while (f.read(chunk, 8)) {
        if (std::memcmp(chunk, "data", 4) == 0) {
            uint32_t data_size;
            std::memcpy(&data_size, chunk + 4, 4);
            std::vector<char> data(data_size);
            f.read(data.data(), data_size);
            if (f.gcount() < (std::streamsize)data_size) return false;

            const bool is_f32 = (audio_format == 3);
            const bool is_pcm16 = (audio_format == 1 && bits == 16);
            if (!is_f32 && !is_pcm16) return false;

            const size_t frame_count = data_size / (channels * (is_f32 ? 4 : 2));
            samples.reserve(frame_count);
            for (size_t i = 0; i < frame_count; ++i) {
                float s;
                if (is_f32) {
                    std::memcpy(&s, data.data() + i * channels * 4, 4);
                } else {
                    int16_t s16;
                    std::memcpy(&s16, data.data() + i * channels * 2, 2);
                    s = s16 / 32768.0f;
                }
                samples.push_back(s);  // 多声道取左声道
            }
            sample_rate = sr;
            return true;
        }
        // 跳过其他 chunk（chunk 尾对齐到 2 字节）
        uint32_t chunk_size;
        std::memcpy(&chunk_size, chunk + 4, 4);
        f.seekg(chunk_size + (chunk_size % 2), std::ios::cur);
    }
    return false;
}

int main(int argc, char* argv[]) {
    // ============ 默认值 ============
    RunMode run_mode = RunMode::VAD;
    std::string test_llm_prompt;
    std::vector<std::string> test_llm_rounds;
    std::string test_asr_wav;
    std::string test_asr_model_override;
    std::string test_tts_text;
    int test_abort_round = 0;
    std::string llm_model_path = "../models/Qwen3.5-0.8B-Q4_0.gguf";
    std::string asr_model_path = "../models/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17";
    std::string tts_model_path = "../models/vits-icefall-zh-aishell3";
    int play_rate = 8000;
    std::string capture_device;
    std::string playback_device;
    int n_threads = 4;
    int n_asr_threads = 2;
    int n_tts_threads = 2;
    int n_threads_batch = 8;
    // 线程亲和核集（P1-a）：X60 为 2 簇×4 核、每簇独立 1MB L2。
    // 实测(2026-08-24)：LLM 默认【不绑核】——decode 4 线程无论绑不绑都是
    // ~178ms/tok（调度器自会归簇），而 prefill 需要全 8 核：绑 0-3 会把
    // 8 个 batch 线程挤进 4 核，hybrid 模型 prefill 直接慢 3.5 倍。
    // tts=4-7 在生产流水线中把 TTS 隔离到簇 1，避免与 LLM 抢核；
    // 若生产实测 decode 被抢核劣化，可经 ini 设 llm affinity=0-3（代价
    // 是 prefill 变慢）。空串 = 不绑定
    std::string llm_affinity = "";
    std::string tts_affinity = "4-7";
    bool tts_debug_wav = false;
    // 首句提前切分长度（码点）：首句满 N 字即推 TTS 压首响延迟；0 = 关闭。
    // 后续句子有逗号/句号切分 + TTS 流水线缓冲兜底，不需要提前切
    int tts_first_len = 8;
    int llm_n_predict = 200;  ///< 单轮生成 token 硬上限（防偶发长篇）
#ifdef TARGET_ARCH_RISCV
    std::string asr_provider = "spacemit";
    std::string vad_provider = "spacemit";
    std::string tts_provider = "spacemit";
#else
    std::string asr_provider = "cpu";
    std::string vad_provider = "cpu";
    std::string tts_provider = "cpu";
#endif

    // ============ 加载 INI 配置 ============
    // 默认读取 config/default.ini，--config <path> 可指定其他文件
    {
        std::string ini_path = "config/default.ini";
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
                ini_path = argv[++i];
                break;
            }
        }
        IniParser ini;
        if (ini.load(ini_path)) {
            if (ini.hasKey("models", "llm"))  llm_model_path  = ini.get("models", "llm");
            if (ini.hasKey("models", "asr"))  asr_model_path  = ini.get("models", "asr");
            if (ini.hasKey("models", "tts"))  tts_model_path  = ini.get("models", "tts");
            if (ini.hasKey("audio", "play_rate"))       play_rate       = ini.getInt("audio", "play_rate", 8000);
            if (ini.hasKey("audio", "capture_device"))  capture_device  = ini.get("audio", "capture_device");
            if (ini.hasKey("audio", "playback_device")) playback_device = ini.get("audio", "playback_device");
            if (ini.hasKey("asr", "threads"))  n_asr_threads  = ini.getInt("asr", "threads", 2);
            if (ini.hasKey("tts", "threads"))  n_tts_threads  = ini.getInt("tts", "threads", 2);
            if (ini.hasKey("llm", "threads"))  n_threads      = ini.getInt("llm", "threads", 4);
            if (ini.hasKey("llm", "n_threads_batch")) n_threads_batch = ini.getInt("llm", "n_threads_batch", 8);
            if (ini.hasKey("llm", "n_predict")) llm_n_predict = ini.getInt("llm", "n_predict", 200);
            if (ini.hasKey("llm", "affinity"))  llm_affinity   = ini.get("llm", "affinity");
            if (ini.hasKey("tts", "affinity"))  tts_affinity   = ini.get("tts", "affinity");
            if (ini.hasKey("tts", "debug_wav")) tts_debug_wav  = ini.getInt("tts", "debug_wav", 0) != 0;
            if (ini.hasKey("tts", "first_sentence_len")) tts_first_len = ini.getInt("tts", "first_sentence_len", 8);
            if (ini.hasKey("asr", "provider")) asr_provider = ini.get("asr", "provider");
            if (ini.hasKey("vad", "provider")) vad_provider = ini.get("vad", "provider");
            if (ini.hasKey("tts", "provider")) tts_provider = ini.get("tts", "provider");
            if (ini.hasKey("mode", "type")) {
                std::string mode = ini.get("mode", "type");
                if (mode == "manual") run_mode = RunMode::MANUAL;
            }
        }
    }

    // ============ 解析 CLI 参数（覆盖 INI） ============
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--manual") == 0) {
            run_mode = RunMode::MANUAL;
        } else if (std::strcmp(argv[i], "--vad") == 0) {
            run_mode = RunMode::VAD;
        } else if (std::strcmp(argv[i], "--test-llm") == 0 && i + 1 < argc) {
            test_llm_prompt = argv[++i];
            // 后续参数全部视为多轮提问（直到遇到下一个选项）
            while (i + 1 < argc && argv[i + 1][0] != '-') {
                test_llm_rounds.push_back(argv[++i]);
            }
        } else if (std::strcmp(argv[i], "--test-abort") == 0 && i + 1 < argc) {
            test_abort_round = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--llm-model") == 0 && i + 1 < argc) {
            llm_model_path = argv[++i];
        } else if (std::strcmp(argv[i], "--test-asr") == 0 && i + 1 < argc) {
            test_asr_wav = argv[++i];
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                test_asr_model_override = argv[++i];
            }
        } else if (std::strcmp(argv[i], "--test-tts") == 0 && i + 1 < argc) {
            test_tts_text = argv[++i];
        } else if (std::strcmp(argv[i], "--asr-model") == 0 && i + 1 < argc) {
            asr_model_path = argv[++i];
        } else if (std::strcmp(argv[i], "--tts-model") == 0 && i + 1 < argc) {
            tts_model_path = argv[++i];
        } else if (std::strcmp(argv[i], "--play-rate") == 0 && i + 1 < argc) {
            play_rate = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--capture-device") == 0 && i + 1 < argc) {
            capture_device = argv[++i];
        } else if (std::strcmp(argv[i], "--playback-device") == 0 && i + 1 < argc) {
            playback_device = argv[++i];
        } else if (std::strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
            n_threads = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--asr-threads") == 0 && i + 1 < argc) {
            n_asr_threads = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--tts-threads") == 0 && i + 1 < argc) {
            n_tts_threads = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--llm-n-batch") == 0 && i + 1 < argc) {
            n_threads_batch = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--llm-n-predict") == 0 && i + 1 < argc) {
            llm_n_predict = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--llm-affinity") == 0 && i + 1 < argc) {
            llm_affinity = argv[++i];
        } else if (std::strcmp(argv[i], "--tts-affinity") == 0 && i + 1 < argc) {
            tts_affinity = argv[++i];
        } else if (std::strcmp(argv[i], "--tts-debug-wav") == 0) {
            tts_debug_wav = true;
        } else if (std::strcmp(argv[i], "--tts-first-len") == 0 && i + 1 < argc) {
            tts_first_len = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--asr-provider") == 0 && i + 1 < argc) {
            asr_provider = argv[++i];
        } else if (std::strcmp(argv[i], "--vad-provider") == 0 && i + 1 < argc) {
            vad_provider = argv[++i];
        } else if (std::strcmp(argv[i], "--tts-provider") == 0 && i + 1 < argc) {
            tts_provider = argv[++i];
        } else if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            ++i;  // 已在 INI 加载阶段处理
        } else if (std::strcmp(argv[i], "--help") == 0) {
            std::cout << "Usage: voice_bot [--config <ini>] [--manual|--vad] [--help] [--test-llm <prompt> ...] [--test-asr <wav>]" << std::endl;
            std::cout << "  --config <path>   指定 INI 配置文件（CLI 参数可覆盖 INI 中的值）" << std::endl;
            std::cout << "  --manual          键盘手动模式（按住空格录音）" << std::endl;
            std::cout << "  --vad             VAD 自动检测模式（默认）" << std::endl;
            std::cout << "  --test-llm <prompt> [q2 q3...]  LLM 自测模式（支持多轮连续提问）" << std::endl;
            std::cout << "  --test-asr <wav> [model_dir]  ASR 自测模式（读 wav 测识别精度/速度）" << std::endl;
            std::cout << "  --test-tts <text>  TTS 自测模式（合成 3 次测速度，配合 --tts-provider A/B）" << std::endl;
            std::cout << "  --llm-model <path>  LLM 模型路径（默认: ../models/Qwen3.5-2B-Q4_0.gguf）" << std::endl;
            std::cout << "  --asr-model <path>  ASR 模型目录路径（默认: ../models/sherpa-onnx-...-14M-...）" << std::endl;
            std::cout << "  --tts-model <path>  TTS 模型目录路径（默认: ../models/vits-icefall-zh-aishell3）" << std::endl;
            std::cout << "  --play-rate <rate>  TTS 播放采样率 Hz（默认: 8000）" << std::endl;
            std::cout << "  --capture-device <alsa>  录音 ALSA 设备名" << std::endl;
            std::cout << "  --playback-device <alsa> 播放 ALSA 设备名" << std::endl;
            std::cout << "  --threads <n>      LLM 推理线程数（默认: 4）" << std::endl;
            std::cout << "  --llm-n-batch <n>  LLM prefill 批处理线程数（默认: 8）" << std::endl;
            std::cout << "  --llm-n-predict <n>  单轮生成 token 硬上限（默认: 200）" << std::endl;
            std::cout << "  --llm-affinity <set>  LLM 线程亲和核集（默认: 不绑定；prefill 需全核，绑核会拖慢）" << std::endl;
            std::cout << "  --tts-affinity <set>  TTS 线程亲和核集，如 4-7（默认: 4-7，空串禁用）" << std::endl;
            std::cout << "  --tts-debug-wav   保存 TTS 调试 WAV 到 /tmp（默认关）" << std::endl;
            std::cout << "  --tts-first-len <n>  首句满 n 字即推 TTS 压首响延迟（默认: 8，0 关闭）" << std::endl;
            std::cout << "  --asr-threads <n>  ASR 识别线程数（默认: 2）" << std::endl;
            std::cout << "  --tts-threads <n>  TTS 合成线程数（默认: 2）" << std::endl;
            std::cout << "  --asr-provider <cpu|spacemit>  ASR 推理后端（RISC-V 默认: spacemit）" << std::endl;
            std::cout << "  --vad-provider <cpu|spacemit>  VAD 推理后端（RISC-V 默认: spacemit）" << std::endl;
            std::cout << "  --tts-provider <cpu|spacemit>  TTS 推理后端（RISC-V 默认: spacemit）" << std::endl;
            return 0;
        }
    }

    std::cout << "--- Voice Bot (Full Pipeline) ---" << std::endl;

    // 解析线程亲和核集（P1-a）：LLM 计算线程由 llm_worker 派生并继承掩码
    const std::vector<int> llm_cores = affinity::parseRange(llm_affinity);
    const std::vector<int> tts_cores = affinity::parseRange(tts_affinity);
    if (!llm_cores.empty() || !tts_cores.empty()) {
        std::cout << "[Affinity] llm=" << affinity::toString(llm_cores)
                  << " tts=" << affinity::toString(tts_cores) << std::endl;
    }

    // LLM 自测模式：只加载 LLM，直接流式生成指定文本，验证生成链路与速度
    if (!test_llm_prompt.empty()) {
        std::cout << "Loading Qwen (LLM)..." << std::endl;
        LLMContext llm;
        auto t_load0 = std::chrono::steady_clock::now();
    if (!llm.load_model(llm_model_path, n_threads, n_threads_batch)) return -1;
    llm.setMaxPredict(llm_n_predict);
        llm.setMaxPredict(llm_n_predict);
        auto t_load1 = std::chrono::steady_clock::now();
        double load_ms = std::chrono::duration<double, std::milli>(t_load1 - t_load0).count();
        std::cout << "[test-llm] 模型加载 " << load_ms / 1000.0 << "s" << std::endl;

        auto run_round = [&](const std::string& prompt, int round_no) {
            std::atomic<bool> llm_done{false};
            std::atomic<long> token_count{0};
            bool abort_requested = false;
            auto t_gen0 = std::chrono::steady_clock::now();
            std::thread llm_thread([&]() {
                pthread_setname_np(pthread_self(), "llm_worker");
                affinity::pinSelf(llm_cores);
                llm.generate_response(prompt, [&](std::string token) {
                    token_count++;
                    std::cout << token << std::flush;
                });
                llm_done = true;
            });

            while (!llm_done) {
                // 模拟打断：指定轮次生成 500ms 后强制中止（触发 abort → KV 回滚路径）
                if (round_no == test_abort_round && !abort_requested) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    abort_requested = true;
                    llm.requestStop();
                    std::cout << "\n[test-llm] 模拟打断 (requestStop)..." << std::endl;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            llm_thread.join();
            auto t_gen1 = std::chrono::steady_clock::now();

            double gen_ms = std::chrono::duration<double, std::milli>(t_gen1 - t_gen0).count();
            long n = token_count.load();
            std::cout << "\n[test-llm] 第" << round_no << "轮 | 生成 " << gen_ms / 1000.0
                      << "s | tokens=" << n << " | " << (n > 0 ? gen_ms / n : 0)
                      << " ms/token (" << (n > 0 ? n * 1000.0 / gen_ms : 0) << " tok/s)"
                      << " | n_past=" << llm.get_n_past() << std::endl;
        };

        run_round(test_llm_prompt, 1);
        int round_no = 2;
        for (const auto& q : test_llm_rounds) {
            std::cout << "\n=== 第 " << round_no << " 轮提问: " << q << " ===" << std::endl;
            run_round(q, round_no);
            ++round_no;
        }
        return 0;
    }

    // ASR 自测模式：读 wav 整段送离线识别，测精度与速度
    if (!test_asr_wav.empty()) {
        std::string asr_test_model = test_asr_model_override.empty() ? asr_model_path : test_asr_model_override;

        std::vector<float> samples;
        int sample_rate = 0;
        if (!readWavFile(test_asr_wav, samples, sample_rate)) {
            std::cerr << "[test-asr] 读取 wav 失败: " << test_asr_wav << std::endl;
            return -1;
        }
        std::cout << "[test-asr] wav: " << sample_rate << "Hz, " << samples.size() << " 样本 ("
                  << samples.size() / (double)sample_rate << "s)" << std::endl;

        // 重采样到 16kHz（如果输出不是 16k）
        if (sample_rate != 16000) {
            std::cout << "[test-asr] 重采样 " << sample_rate << " -> 16000 Hz..." << std::endl;
            // Accept as-is, SenseVoice model handles sample rate internally
        }

        OfflineASR asr_offline;
        if (!asr_offline.load_model(asr_test_model, n_asr_threads, asr_provider)) return -1;

        auto t0 = std::chrono::steady_clock::now();
        std::string text = asr_offline.transcribe(samples);
        auto t1 = std::chrono::steady_clock::now();

        double audio_sec = samples.size() / 16000.0;
        double proc_sec = std::chrono::duration<double>(t1 - t0).count();
        std::cout << "[test-asr] 音频 " << audio_sec << "s | 处理 " << proc_sec
                  << "s | RTF=" << (audio_sec > 0 ? proc_sec / audio_sec : 0) << std::endl;
        std::cout << "[test-asr] 识别结果: " << text << std::endl;
        return 0;
    }

    // TTS 自测模式：合成同一句 3 次，测合成速度（EP A/B 用）
    if (!test_tts_text.empty()) {
        std::cout << "Loading Sherpa (TTS)..." << std::endl;
        TTSContext tts;
        if (!tts.load_model(tts_model_path, n_tts_threads, tts_provider)) return -1;

        const std::vector<std::string> sentences = {
            test_tts_text,
            "今天天气不错，适合出去走走。",
            "中山大学位于广州市，是一所历史悠久的大学。",
        };
        for (size_t r = 0; r < sentences.size(); ++r) {
            auto t0 = std::chrono::steady_clock::now();
            std::vector<float> audio = tts.synthesize(sentences[r]);
            auto t1 = std::chrono::steady_clock::now();
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            double audio_sec = audio.size() / (double)tts.getSampleRate();
            std::cout << "[test-tts] 第" << (r + 1) << "句 | " << ms << "ms | 音频 "
                      << audio_sec << "s | RTF=" << (audio_sec > 0 ? ms / 1000.0 / audio_sec : 0)
                      << (audio.empty() ? " | 合成失败" : "") << std::endl;
        }
        return 0;
    }

    // 1. 初始化音频硬件
    AudioDeviceConfig audio_cfg;
    if (!capture_device.empty()) audio_cfg.capture_device_name = capture_device.c_str();
    if (!playback_device.empty()) audio_cfg.playback_device_name = playback_device.c_str();
    audio_cfg.play_rate = play_rate;
    AudioDevice audio_dev(audio_cfg);

    // 2. 加载 Silero VAD（唯一 VAD 引擎，带 AEC 打断支持）
    SileroVAD silero_vad;
    {
        bool vad_ok = silero_vad.init("../models/silero_vad.onnx", 0.5f, 0.3f, 0.1f,
                                      20.0f, 512, vad_provider);
        if (!vad_ok) {
            std::cerr << "[ERROR] Silero VAD 加载失败，无法继续" << std::endl;
            return -1;
        }
    }

    // 3. 初始化 AEC + 远端参考缓冲（打断机制核心组件）
    AecProcessor aec;
    FarEndRefBuffer far_end_ref;
    {
        int frame_samples = 480;  // 30ms @16kHz
        if (!aec.init(AudioFormat::asr_rate, frame_samples, 128)) {
            std::cerr << "[ERROR] AEC 初始化失败" << std::endl;
            return -1;
        }
        far_end_ref.setTargetRate(AudioFormat::asr_rate);
    }

    // 3. 加载离线 ASR（sherpa-onnx SenseVoice 批式识别）
    std::cout << "Loading Offline ASR..." << std::endl;
    OfflineASR asr_offline;
    bool asr_ok = asr_offline.load_model(asr_model_path, n_asr_threads, asr_provider);
    if (!asr_ok) {
        std::cerr << "Offline ASR 加载失败，终止" << std::endl;
        return -1;
    }

    // 4. 加载 LLM (Qwen3.5-0.8B)
    std::cout << "Loading Qwen (LLM)..." << std::endl;
    LLMContext llm;
    if (!llm.load_model(llm_model_path, n_threads, n_threads_batch)) return -1;

    // 5. 加载 TTS（使用流水线模式，LLM 生成时 TTS 并行合成）
    std::cout << "Loading Sherpa (TTS)..." << std::endl;
    TTSPipeline tts_pipeline;
    tts_pipeline.setDebugWav(tts_debug_wav);
    tts_pipeline.setAffinity(tts_cores);
    {
        // ORT 线程池在 init 时创建：临时将主线程钉到 TTS 核集，
        // 派生的 ORT 会话线程继承该掩码，init 结束后主线程恢复全核
        affinity::ScopedAffinity tts_pin(tts_cores);
        if (!tts_pipeline.init(tts_model_path, n_tts_threads, tts_provider)) {
            std::cerr << "Failed to load TTS model. Check path!" << std::endl;
            return -1;
        }
    }

    // TTS 模型采样率 vs 播放采样率 对比校验
    {
        int tts_rate = tts_pipeline.getSampleRate();
        if (tts_rate > 0 && tts_rate != audio_dev.getPlayRate()) {
            std::cout << "\033[33m[WARN] TTS model outputs " << tts_rate
                      << "Hz but playback is configured as " << audio_dev.getPlayRate()
                      << "Hz. Use --play-rate " << tts_rate << " to match.\033[0m" << std::endl;
        }
    }

    // ============ 打印使用说明 ============
    std::cout << "\n==========================================" << std::endl;
    std::cout << "  System Fully Ready!" << std::endl;
    if (run_mode == RunMode::VAD) {
        std::cout << "  Mode: VAD (Auto Voice Detection)" << std::endl;
        std::cout << "  Just speak, system will auto-detect." << std::endl;
        std::cout << "  Press [ESC] to quit." << std::endl;
    } else {
        std::cout << "  Mode: Manual (Keyboard)" << std::endl;
        std::cout << "  Hold [SPACE] to speak. Release to send." << std::endl;
        std::cout << "  Press [ESC] to quit." << std::endl;
    }
    std::cout << "  ASR: SenseVoice (offline batch)" << std::endl;
    std::cout << "==========================================\n" << std::endl;

    // ============ 主循环 ============
    bool running = true;
    TestState state = TestState::IDLE;
    std::string user_text = "";

    // Silero VAD 预滚缓冲：存最近 1s 音频，语音段就绪后追加到段前防止吞字
    std::vector<float> pre_roll;

    // ============ 计时初始化 ============
    std::signal(SIGINT, onSignal);    // Ctrl+C 时正常退出并打印报告
    std::signal(SIGTERM, onSignal);
    Timer::begin("TOTAL");                  // 全程运行时间
    TestState timed_state = state;          // 当前正在计时的状态
    Timer::begin(stateName(timed_state));

    while (running) {
        // 键盘输入始终检测（ESC 退出在两种模式下都需要）
        int input = audio_dev.processInput();
        if (input == 2) running = false;

        switch (state) {
            // ============================================================
            // IDLE 状态
            // ============================================================
            case TestState::IDLE:
                if (run_mode == RunMode::MANUAL) {
                    if (input == 1) {
                        if (audio_dev.isPlaying()) {
                            audio_dev.stopPlaying();
                        }
                        audio_dev.startRecording();
                        state = TestState::RECORDING;
                        std::cout << "\n[Listening]..." << std::flush;
                    }
                } else {
                    // ---- VAD 模式：录音设备始终运行，Silero VAD 检测语音段 ----
                    if (!audio_dev.isRecording()) {
                        if (audio_dev.isPlaying()) {
                            audio_dev.stopPlaying();
                        }
                        if (!audio_dev.startRecording()) {
                            std::cerr << "[ERROR] IDLE: startRecording() 失败!" << std::endl;
                        }
                        silero_vad.reset();
                        pre_roll.clear();
                    }
                    if (audio_dev.isPlaying()) {
                        audio_dev.stopPlaying();
                    }

                    std::vector<float> chunk = audio_dev.fetchRecordedData();
                    if (!chunk.empty()) {
                        pre_roll.insert(pre_roll.end(), chunk.begin(), chunk.end());
                        const size_t max_pre_roll = 1 * AudioFormat::asr_rate;
                        if (pre_roll.size() > max_pre_roll) {
                            pre_roll.erase(pre_roll.begin(), pre_roll.end() - max_pre_roll);
                        }
                        silero_vad.acceptWaveform(chunk);
                    }

                    static bool was_detected = false;
                    if (silero_vad.isDetected() && !was_detected) {
                        std::cout << "\n[Listening]..." << std::flush;
                        was_detected = true;
                    }
                    if (!silero_vad.isDetected()) {
                        was_detected = false;
                    }

                    if (!silero_vad.isEmpty()) {
                        auto seg = silero_vad.front();
                        audio_dev.stopRecording();

                        std::vector<float> full_audio;
                        size_t pre_roll_samples = AudioFormat::asr_rate / 2;
                        if (pre_roll.size() > pre_roll_samples) {
                            auto start = pre_roll.end() - pre_roll_samples;
                            full_audio.insert(full_audio.end(), start, pre_roll.end());
                        } else {
                            full_audio = pre_roll;
                        }
                        full_audio.insert(full_audio.end(), seg.samples.begin(), seg.samples.end());

                        std::string text;
                        if (!full_audio.empty()) {
                            std::cout << " [ASR] Transcribing "
                                      << full_audio.size() / (float)AudioFormat::asr_rate
                                      << "s..." << std::flush;
                            text = asr_offline.transcribe(full_audio);
                            std::cout << "\r                              \r" << std::flush;
                        }
                        silero_vad.pop();
                        pre_roll.clear();

                        if (isValidQuery(text)) {
                            std::cout << "\r[You]: " << text << "               " << std::endl;
                            user_text = text;
                            state = TestState::GENERATING;
                        }
                    }
                }
                break;

            // ============================================================
            // RECORDING 状态
            // ============================================================
            case TestState::RECORDING:
                {
                    std::vector<float> chunk = audio_dev.fetchRecordedData();
                    static std::vector<float> audio_buffer;
                    audio_buffer.insert(audio_buffer.end(), chunk.begin(), chunk.end());

                    bool recording_done = false;
                    if (run_mode == RunMode::MANUAL) {
                        if (input == 3) recording_done = true;
                    } else {
                        if (input == 3) recording_done = true;
                    }

                    if (recording_done) {
                        std::vector<float> remaining = audio_dev.fetchRecordedData();
                        audio_dev.stopRecording();
                        audio_buffer.insert(audio_buffer.end(), remaining.begin(), remaining.end());

                        std::string text;
                        if (!audio_buffer.empty()) {
                            std::cout << " [ASR] Transcribing " << audio_buffer.size() / (float)AudioFormat::asr_rate << "s..." << std::flush;
                            text = asr_offline.transcribe(audio_buffer);
                            std::cout << "\r                              \r" << std::flush;
                        }
                        audio_buffer.clear();

                        if (isValidQuery(text)) {
                            std::cout << "\r[You]: " << text << "               " << std::endl;
                            user_text = text;
                            state = TestState::GENERATING;
                        } else {
                            if (!text.empty()) {
                                std::cout << "\r[You]: " << text << " (太短，忽略)    " << std::endl;
                            }
                            state = TestState::IDLE;
                        }
                    }
                }
                break;

            // ============================================================
            // GENERATING 状态（LLM 独立线程 + 主循环轮询打断）
            // ============================================================
            case TestState::GENERATING:
                {
                    std::cout << "[AI]: " << std::flush;

                    std::string sentence_buffer = "";
                    bool is_thinking = false;
                    bool first_sentence_pushed = false;

                    audio_dev.startPlaying();
                    far_end_ref.clear();
                    aec.reset();
                    tts_pipeline.start(audio_dev, &far_end_ref);

                    Timer::begin("LLM");
                    std::atomic<bool> llm_done{false};
                    std::thread llm_thread([&]() {
                        pthread_setname_np(pthread_self(), "llm_worker");
                        affinity::pinSelf(llm_cores);
                        llm.generate_response(user_text, [&](std::string token) {
                            if (token.find("<think") != std::string::npos) {
                                is_thinking = true;
                                std::cout << "\033[90m\n[Thinking process...]\n" << std::flush;
                                return;
                            }
                            if (token.find("</think") != std::string::npos) {
                                is_thinking = false;
                                std::cout << "\033[0m\n[Speaking...]\n" << std::flush;
                                return;
                            }

                            std::cout << token << std::flush;
                            if (is_thinking) return;

                            sentence_buffer += token;

                            // ---- 分句策略（首响延迟关键路径）----
                            // 1. 强标点（。！？.!?\n）→ 立即切分（原有行为）
                            // 2. 逗号（，,）→ 也切分：TTS 提前开工，LLM 边生成
                            //    边出声；需 ≥2 码点防碎句
                            // 3. 首句提前切分：首句尚未出声且无任何标点时，满
                            //    N 码点即推（默认 8，ini 可调/关闭）——覆盖首句
                            //    很长且不带逗号的情形
                            const bool strong_break =
                                sentence_buffer.find_first_of("。！？\n.!?") != std::string::npos;
                            const bool comma_break =
                                sentence_buffer.find_first_of("，,") != std::string::npos &&
                                utf8Len(sentence_buffer) >= 2;
                            const bool first_break =
                                !first_sentence_pushed && tts_first_len > 0 &&
                                utf8Len(sentence_buffer) >= (size_t)tts_first_len;

                            if (strong_break || comma_break || first_break) {
                                bool has_valid_char = false;
                                for (char c : sentence_buffer) {
                                    if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
                                        has_valid_char = true;
                                        break;
                                    }
                                }

                                if (has_valid_char) {
                                    tts_pipeline.pushSentence(sentence_buffer);
                                    first_sentence_pushed = true;
                                }
                                sentence_buffer.clear();
                            }
                        });
                        llm_done = true;
                    });

                    // 等待 LLM 生成完毕（仅检测 ESC）
                    bool quit = false;
                    while (!llm_done && !quit) {
                        if (g_user_stop) { quit = true; break; }
                        if (audio_dev.processInput() == 2) { quit = true; break; }
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }

                    if (quit) {
                        llm.requestStop();
                        tts_pipeline.stop();
                        llm_thread.join();
                        Timer::end("LLM");
                        audio_dev.stopRecording();
                        audio_dev.stopPlaying();
                        running = false;
                        state = TestState::IDLE;
                        break;
                    }

                    llm_thread.join();
                    Timer::end("LLM");

                    if (!running) {
                        tts_pipeline.stop();
                        audio_dev.stopRecording();
                        audio_dev.stopPlaying();
                        state = TestState::IDLE;
                        break;
                    }

                    // 推送剩余句子，等待 TTS 合成完毕
                    if (!sentence_buffer.empty()) {
                        tts_pipeline.pushSentence(sentence_buffer);
                    }
                    Timer::begin("TTS-wait");
                    tts_pipeline.finish();
                    Timer::end("TTS-wait");

                    std::cout << "\033[0m" << std::endl;

                    state = TestState::PLAYBACK;
                }
                break;

            // ============================================================
            // PLAYBACK 状态
            // ============================================================
            case TestState::PLAYBACK:
                {
                    if (!audio_dev.isRecording()) {
                        audio_dev.startRecording();
                        silero_vad.reset();
                    }

                    static const int AEC_FRAME = 480;
                    static auto pb_start = std::chrono::steady_clock::now();
                    static auto pb_empty_since = std::chrono::steady_clock::now();
                    static bool pb_was_empty = false;
                    static int barge_detect_frames = 0;
                    static const int BARGE_CONFIRM_FRAMES = 6;

                    static bool pb_first = true;
                    if (pb_first) {
                        pb_empty_since = std::chrono::steady_clock::now();
                        pb_was_empty = false;
                        pb_start = std::chrono::steady_clock::now();
                        barge_detect_frames = 0;
                        pb_first = false;
                    }

                    std::vector<float> mic_chunk = audio_dev.fetchRecordedData();
                    bool barge_triggered = false;

                    if (!mic_chunk.empty()) {
                        std::vector<float> ref_frame(AEC_FRAME);
                        std::vector<float> aec_out(AEC_FRAME);
                        size_t offset = 0;

                        while (offset + AEC_FRAME <= mic_chunk.size()) {
                            bool has_ref = far_end_ref.fetchFrames(ref_frame.data(), AEC_FRAME);
                            aec.processFrame(mic_chunk.data() + offset, ref_frame.data(), aec_out.data());

                            silero_vad.acceptWaveform(aec_out);

                            if (silero_vad.isDetected()) {
                                barge_detect_frames++;
                                if (barge_detect_frames >= BARGE_CONFIRM_FRAMES) {
                                    barge_triggered = true;
                                    break;
                                }
                            } else {
                                barge_detect_frames = 0;
                            }
                            offset += AEC_FRAME;
                        }
                    }

                    if (barge_triggered) {
                        std::cout << "\n[INTERRUPT] 用户打断，停止播放" << std::endl;
                        tts_pipeline.stop();
                        audio_dev.stopPlaying();
                        audio_dev.stopRecording();
                        silero_vad.reset();
                        far_end_ref.clear();
                        aec.reset();
                        pb_first = true;
                        state = TestState::IDLE;
                        break;
                    }

                    if (audio_dev.isPlayBufferEmpty()) {
                        if (!pb_was_empty) {
                            pb_empty_since = std::chrono::steady_clock::now();
                            pb_was_empty = true;
                        }
                        if (std::chrono::steady_clock::now() - pb_empty_since > std::chrono::milliseconds(150)) {
                            audio_dev.stopPlaying();
                            audio_dev.stopRecording();
                            silero_vad.reset();
                            far_end_ref.clear();
                            aec.reset();
                            pb_first = true;
                            state = TestState::IDLE;
                            break;
                        }
                    } else {
                        pb_was_empty = false;
                    }

                    if (std::chrono::steady_clock::now() - pb_start > std::chrono::seconds(30)) {
                        std::cout << "\n[PLAYBACK] 30s 超时，强制退出" << std::endl;
                        audio_dev.stopPlaying();
                        audio_dev.stopRecording();
                        silero_vad.reset();
                        far_end_ref.clear();
                        aec.reset();
                        pb_first = true;
                        state = TestState::IDLE;
                        break;
                    }

                    if (input == 2) {
                        audio_dev.stopPlaying();
                        audio_dev.stopRecording();
                        silero_vad.reset();
                        far_end_ref.clear();
                        aec.reset();
                        pb_first = true;
                        state = TestState::IDLE;
                        break;
                    }
                }
                break;
            }

        // ---- 状态切换计时：每次状态迁移结束旧状态计时并开始新状态计时 ----
        if (state != timed_state) {
            std::cout << "\n[STATE] " << stateName(timed_state) << " -> " << stateName(state) << std::endl;
            Timer::end(stateName(timed_state));
            timed_state = state;
            Timer::begin(stateName(timed_state));
        }

        // Ctrl+C / SIGTERM：置标志位后由主循环安全退出
        if (g_user_stop) running = false;

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // ============ 计时收尾：打印最终报告 ============
    Timer::end(stateName(timed_state));
    Timer::end("TOTAL");
    Timer::report();

    return 0;
}
