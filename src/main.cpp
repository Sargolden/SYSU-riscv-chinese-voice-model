#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>
#include <atomic>
#include <csignal>
#include <cmath>
#include <cctype>
#include <pthread.h>
#include "AudioDevice.hpp"
#include "SileroVAD.hpp"
#include "ASR.hpp"
#include "LLM.hpp"
#include "TTS.hpp"
#include "IniParser.hpp"
#include "ThreadAffinity.hpp"
#include "AecProcessor.hpp"
#include "FarEndRefBuffer.hpp"

// Ctrl+C / SIGTERM 终止标志：仅置标志位，由主循环安全退出
static volatile std::sig_atomic_t g_user_stop = 0;
static void onSignal(int) { g_user_stop = 1; }

enum class TestState {
    IDLE,
    RECORDING,
    GENERATING,
    PLAYBACK
};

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
 * @brief TTS 文本规整：把 ASCII 字母替换为中文读音
 *
 * VITS 中文词典对英文字母 OOV 会静默丢字（lexicon "OOV x. Ignore it!"），
 * 如 "A有什么特性" 的 "A" 播不出来。整句映射为中文读音规避丢失。
 */
static std::string normalizeForTTS(const std::string& s) {
    static const char* kNames[] = {
        "诶", "比", "西", "第", "亿", "爱福", "鸡", "诶吃", "爱", "杰", "凯",
        "爱偶", "爱母", "恩", "欧", "批", "扣", "啊", "爱死", "提", "优",
        "维", "达不溜", "爱克斯", "歪", "贼"
    };
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c < 0x80 && std::isalpha(c)) {
            out += kNames[std::tolower(c) - 'a'];
        } else {
            out += static_cast<char>(c);
        }
    }
    return out;
}

int main(int argc, char* argv[]) {
    // ============ 默认值 ============
    RunMode run_mode = RunMode::VAD;
    std::string llm_model_path = "../models/Qwen3-1.7B-Q4_0.gguf";
    std::string asr_model_path = "../models/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17";
    std::string tts_model_path = "../models/vits-icefall-zh-aishell3";
    int play_rate = 8000;
    std::string capture_device;
    std::string playback_device;
    int n_threads = 4;
    int n_asr_threads = 2;
    int n_tts_threads = 2;
    int n_threads_batch = 8;
    // 线程亲和核集（P1-a）。
    // 空串 = 不绑定。板级默认值由 boards/<BOARD>.ini 提供；
    // X60 实测：LLM 默认不绑核，TTS 绑 4-7 与 LLM 隔离。
    std::string llm_affinity = "";
    std::string tts_affinity = "";
    // 首句提前切分长度（码点）：首句满 N 字即推 TTS 压首响延迟；0 = 关闭。
    // 后续句子有逗号/句号切分 + TTS 流水线缓冲兜底，不需要提前切
    int tts_first_len = 8;
    int llm_n_predict = 200;  ///< 单轮生成 token 硬上限（防偶发长篇）

    // 推理后端默认值：优先使用纯 cpu，保证任何 RISC-V 板卡都能直接跑通。
    // 若板卡支持 SpacemiT ORT 等加速，由 boards/<BOARD>.ini 覆盖。
    std::string asr_provider = "cpu";
    std::string vad_provider = "cpu";
    std::string tts_provider = "cpu";

    // VAD 参数（默认值与原硬编码一致，ini [vad] 段可覆盖）
    float vad_threshold        = 0.5f;   ///< 语音判定阈值，越低越灵敏
    float vad_min_silence      = 0.3f;   ///< 最短静音时长（秒），触发语音段结束
    float vad_min_speech       = 0.1f;   ///< 最短语音时长（秒），过滤瞬时噪声
    float vad_max_speech       = 20.0f;  ///< 最长语音时长（秒），超时强制截断
    int   vad_window_size      = 512;    ///< 窗口大小（512/1024/1536）
    // 调试：每秒打印一次送入 VAD 的音频电平（dBFS），排查"收不到音"
    bool  dbg_capture_rms      = false;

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
            if (ini.hasKey("tts", "first_sentence_len")) tts_first_len = ini.getInt("tts", "first_sentence_len", 8);
            if (ini.hasKey("asr", "provider")) asr_provider = ini.get("asr", "provider");
            if (ini.hasKey("vad", "provider")) vad_provider = ini.get("vad", "provider");
            if (ini.hasKey("vad", "threshold"))        vad_threshold   = ini.getFloat("vad", "threshold", 0.5f);
            if (ini.hasKey("vad", "min_silence"))      vad_min_silence = ini.getFloat("vad", "min_silence", 0.3f);
            if (ini.hasKey("vad", "min_speech"))       vad_min_speech  = ini.getFloat("vad", "min_speech", 0.1f);
            if (ini.hasKey("vad", "max_speech"))       vad_max_speech  = ini.getFloat("vad", "max_speech", 20.0f);
            if (ini.hasKey("vad", "window_size"))      vad_window_size = ini.getInt("vad", "window_size", 512);
            if (ini.hasKey("debug", "capture_rms"))    dbg_capture_rms = (ini.getInt("debug", "capture_rms", 0) != 0);
            if (ini.hasKey("tts", "provider")) tts_provider = ini.get("tts", "provider");
            if (ini.hasKey("mode", "type")) {
                std::string mode = ini.get("mode", "type");
                if (mode == "manual") run_mode = RunMode::MANUAL;
            }
        }
    }

    // ============ 解析 CLI 参数 ============
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--manual") == 0) {
            run_mode = RunMode::MANUAL;
        } else if (std::strcmp(argv[i], "--vad") == 0) {
            run_mode = RunMode::VAD;
        } else if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            ++i;  // 已在 INI 加载阶段处理
        } else if (std::strcmp(argv[i], "--help") == 0) {
            std::cout << "Usage: voice_bot [--config <ini>] [--manual|--vad] [--help]" << std::endl;
            std::cout << "  --config <path>   指定 INI 配置文件（模型路径/线程数等均在 INI 中设置）" << std::endl;
            std::cout << "  --manual          键盘手动模式（按住空格录音）" << std::endl;
            std::cout << "  --vad             VAD 自动检测模式（默认）" << std::endl;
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

    // 1. 初始化音频硬件
    AudioDeviceConfig audio_cfg;
    if (!capture_device.empty()) audio_cfg.capture_device_name = capture_device.c_str();
    if (!playback_device.empty()) audio_cfg.playback_device_name = playback_device.c_str();
    audio_cfg.play_rate = play_rate;
    AudioDevice audio_dev(audio_cfg);

    // 2. 加载 Silero VAD（唯一 VAD 引擎，带 AEC 打断支持）
    SileroVAD silero_vad;
    {
        bool vad_ok = silero_vad.init("../models/silero_vad.onnx",
                                      vad_threshold, vad_min_silence, vad_min_speech,
                                      vad_max_speech, vad_window_size, vad_provider);
        if (vad_ok) {
            std::cout << "[SileroVAD] threshold=" << vad_threshold
                      << " min_silence=" << vad_min_silence
                      << " min_speech=" << vad_min_speech << std::endl;
        }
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

    // 4. 加载离线 ASR（sherpa-onnx SenseVoice 批式识别）
    std::cout << "Loading Offline ASR..." << std::endl;
    OfflineASR asr_offline;
    bool asr_ok = asr_offline.load_model(asr_model_path, n_asr_threads, asr_provider);
    if (!asr_ok) {
        std::cerr << "Offline ASR 加载失败，终止" << std::endl;
        return -1;
    }

    // 5. 加载 LLM (Qwen3-1.7B，见 boards/spacemit_x60.ini)
    std::cout << "Loading Qwen (LLM)..." << std::endl;
    LLMContext llm;
    if (!llm.load_model(llm_model_path, n_threads, n_threads_batch)) return -1;
    llm.setMaxPredict(llm_n_predict);

    // 6. 加载 TTS（使用流水线模式，LLM 生成时 TTS 并行合成）
    std::cout << "Loading Sherpa (TTS)..." << std::endl;
    TTSPipeline tts_pipeline;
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
                      << "Hz. Set audio.play_rate=" << tts_rate << " in the INI to match.\033[0m" << std::endl;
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
    std::signal(SIGINT, onSignal);    // Ctrl+C 时正常退出
    std::signal(SIGTERM, onSignal);

    bool running = true;
    TestState state = TestState::IDLE;
    std::string user_text = "";

    // Silero VAD 预滚缓冲：存最近 1s 音频，语音段就绪后追加到段前防止吞字
    std::vector<float> pre_roll;

    // PLAYBACK 退出时用户在说话（VAD 正在收在途语音）：带回 IDLE 继续收完，
    // 不 reset VAD——否则句子开头被静默丢弃（ASR 对残段产生幻觉文本）
    bool vad_carry = false;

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
                        // vad_carry：在途语音带回时保留 VAD 状态，收完用户这整句话
                        if (!vad_carry) {
                            silero_vad.reset();
                        }
                        pre_roll.clear();
                    }
                    vad_carry = false;
                    if (audio_dev.isPlaying()) {
                        audio_dev.stopPlaying();
                    }

                    std::vector<float> chunk = audio_dev.fetchRecordedData();
                    if (!chunk.empty()) {
                        if (dbg_capture_rms) {
                            static double rms_acc = 0.0;
                            static size_t rms_n = 0;
                            for (float v : chunk) rms_acc += (double)v * v;
                            rms_n += chunk.size();
                            if (rms_n >= (size_t)AudioFormat::asr_rate) {
                                double rms = std::sqrt(rms_acc / rms_n);
                                std::cout << "[DBG] capture RMS " << std::fixed
                                          << (20.0 * std::log10(rms + 1e-9))
                                          << " dBFS" << std::endl;
                                rms_acc = 0.0; rms_n = 0;
                            }
                        }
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

                    // 逃逸舱 watchdog：sherpa-onnx 在内部缓冲超过 max_speech 后会把
                    // 判定阈值静默提到 0.90（voice-activity-detector.cc），持续环境
                    // 噪音下语音段可能永不闭合、缓冲永不排空，表现为"贴麦也不触发"。
                    // isDetected 连续超过 max_speech+5s 视为卡死，reset 恢复阈值
                    // 与模型状态。正常语音会在 max_speech 处被强制收尾，不会误伤
                    static bool vad_stuck_timing = false;
                    static auto vad_detect_since = std::chrono::steady_clock::now();
                    if (silero_vad.isDetected()) {
                        if (!vad_stuck_timing) {
                            vad_detect_since = std::chrono::steady_clock::now();
                            vad_stuck_timing = true;
                        } else if (std::chrono::steady_clock::now() - vad_detect_since >
                                   std::chrono::milliseconds(
                                       static_cast<int>((vad_max_speech + 5.0f) * 1000))) {
                            std::cout << "\n[VAD] 语音段持续超过 "
                                      << (vad_max_speech + 5.0f)
                                      << "s 未闭合（疑似噪音触发库内逃逸舱），已复位"
                                      << std::endl;
                            silero_vad.reset();
                            vad_stuck_timing = false;
                            was_detected = false;
                        }
                    } else {
                        vad_stuck_timing = false;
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
                    if (input == 3) recording_done = true;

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
                                    tts_pipeline.pushSentence(normalizeForTTS(sentence_buffer));
                                    first_sentence_pushed = true;
                                }
                                sentence_buffer.clear();
                            }
                        });
                        llm_done = true;
                    });

                    // 等待 LLM 生成完毕（仅检测 ESC）
                    bool quit = false;
                    static const int GEN_AEC_FRAME = 480;  // 30ms @16kHz，与 AEC 帧长一致
                    while (!llm_done && !quit) {
                        // 取走积压麦克流过 AEC 保温（输出丢弃）：防止进入 PLAYBACK 时
                        // 数秒积压与参考信号错位涌入；同时让 AEC 在播放前保持收敛。
                        // 生成期间的用户说话维持"忽略"语义（思考期打断不在本实现范围）
                        std::vector<float> drain = audio_dev.fetchRecordedData();
                        size_t drain_off = 0;
                        while (drain_off + GEN_AEC_FRAME <= drain.size()) {
                            std::vector<float> ref_frame(GEN_AEC_FRAME);
                            std::vector<float> aec_tmp(GEN_AEC_FRAME);
                            far_end_ref.fetchFrames(ref_frame.data(), GEN_AEC_FRAME);
                            aec.processFrame(drain.data() + drain_off, ref_frame.data(), aec_tmp.data());
                            drain_off += GEN_AEC_FRAME;
                        }
                        if (g_user_stop) { quit = true; break; }
                        if (audio_dev.processInput() == 2) { quit = true; break; }
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }

                    if (quit) {
                        llm.requestStop();
                        tts_pipeline.stop();
                        llm_thread.join();
                        audio_dev.stopRecording();
                        audio_dev.stopPlaying();
                        running = false;
                        state = TestState::IDLE;
                        break;
                    }

                    llm_thread.join();

                    if (!running) {
                        tts_pipeline.stop();
                        audio_dev.stopRecording();
                        audio_dev.stopPlaying();
                        state = TestState::IDLE;
                        break;
                    }

                    // 推送剩余句子，等待 TTS 合成完毕
                    if (!sentence_buffer.empty()) {
                        tts_pipeline.pushSentence(normalizeForTTS(sentence_buffer));
                    }
                    tts_pipeline.finish();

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
                    static const int BARGE_CONFIRM_FRAMES = 15;  // 450ms，防播放尾回声误触发

                    static bool pb_first = true;
                    if (pb_first) {
                        pb_empty_since = std::chrono::steady_clock::now();
                        pb_was_empty = false;
                        pb_start = std::chrono::steady_clock::now();
                        barge_detect_frames = 0;
                        pb_first = false;
                    }

                    // 退出 PLAYBACK 的统一出口。
                    // keep_vad = 用户正在说话（VAD 在途语音）：不停录音、不 reset VAD，
                    // 带回 IDLE 收完这句话——避免状态切换把句子开头吃掉（ASR 幻觉根因之一）
                    auto leavePlayback = [&](bool keep_vad) {
                        tts_pipeline.stop();
                        audio_dev.stopPlaying();
                        if (!keep_vad) {
                            audio_dev.stopRecording();
                            silero_vad.reset();
                        } else {
                            // 保留在途语音，但丢弃已闭合的陈旧段（多为播放期间
                            // 环境噪音的产物），避免带回 IDLE 被当成幻影问句送 ASR
                            silero_vad.clear();
                        }
                        far_end_ref.clear();
                        aec.reset();
                        pb_first = true;
                        vad_carry = keep_vad;
                    };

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

                        // 已闭合的语音段在 PLAYBACK 没有消费者（打断判定只用在途
                        // 状态），多为环境噪音或库内逃逸舱的收尾产物；逐帧丢弃，
                        // 防止在段队列中积压后被带回 IDLE 误识别
                        while (!silero_vad.isEmpty()) {
                            silero_vad.pop();
                        }
                    }

                    if (barge_triggered) {
                        const bool keep = silero_vad.isDetected();
                        std::cout << (keep ? "\n[INTERRUPT] 用户打断，保留在途语音"
                                           : "\n[INTERRUPT] 用户打断，停止播放") << std::endl;
                        leavePlayback(keep);
                        state = TestState::IDLE;
                        break;
                    }

                    if (audio_dev.isPlayBufferEmpty()) {
                        if (!pb_was_empty) {
                            pb_empty_since = std::chrono::steady_clock::now();
                            pb_was_empty = true;
                        }
                        const auto empty_ms =
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - pb_empty_since).count();
                        // 用户在播放尾声开口时不退出：留在 PLAYBACK 由打断逻辑接住
                        // 整句；3s 兜底防回声残余把状态卡死
                        if ((empty_ms > 150 && !silero_vad.isDetected()) || empty_ms > 3000) {
                            leavePlayback(false);
                            state = TestState::IDLE;
                            break;
                        }
                    } else {
                        pb_was_empty = false;
                    }

                    if (std::chrono::steady_clock::now() - pb_start > std::chrono::seconds(30)) {
                        std::cout << "\n[PLAYBACK] 30s 超时，强制退出" << std::endl;
                        leavePlayback(silero_vad.isDetected());
                        state = TestState::IDLE;
                        break;
                    }

                    if (input == 2) {
                        leavePlayback(silero_vad.isDetected());
                        state = TestState::IDLE;
                        break;
                    }
                }
                break;
            }

        // Ctrl+C / SIGTERM：置标志位后由主循环安全退出
        if (g_user_stop) running = false;

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return 0;
}
