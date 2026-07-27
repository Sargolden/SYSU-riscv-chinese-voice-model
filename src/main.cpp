#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>
#include <atomic>
#include <csignal>
#include "AudioDevice_v2.1.hpp"
#include "VAD.hpp"
#include "ASR.hpp"
#include "LLM.hpp"
#include "TTS.hpp"
#include "Timer.hpp"

// Ctrl+C / SIGTERM 终止标志：仅置标志位，由主循环安全退出后打印计时报告
static volatile std::sig_atomic_t g_user_stop = 0;
static void onSignal(int) { g_user_stop = 1; }

enum class TestState {
    IDLE,
    RECORDING,
    RECOGNIZING,
    GENERATING,
    PLAYBACK
};

// 状态名（用于按状态计时）
static const char* stateName(TestState s) {
    switch (s) {
        case TestState::IDLE:        return "STATE:IDLE";
        case TestState::RECORDING:   return "STATE:RECORDING";
        case TestState::RECOGNIZING: return "STATE:RECOGNIZING";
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

int main(int argc, char* argv[]) {
    // ============ 解析命令行参数 ============
    RunMode run_mode = RunMode::VAD;  // 默认 VAD 模式

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--manual") == 0) {
            run_mode = RunMode::MANUAL;
        } else if (std::strcmp(argv[i], "--vad") == 0) {
            run_mode = RunMode::VAD;
        } else if (std::strcmp(argv[i], "--help") == 0) {
            std::cout << "Usage: voice_bot [--manual|--vad] [--help]" << std::endl;
            std::cout << "  --manual  键盘手动模式（按住空格录音）" << std::endl;
            std::cout << "  --vad     VAD 自动检测模式（默认）" << std::endl;
            return 0;
        }
    }

    std::cout << "--- Voice Bot (Full Pipeline) ---" << std::endl;

    // 1. 初始化音频硬件
    AudioDevice audio_dev;

    // 2. 初始化 VAD（如果选择 VAD 模式）
    VADDetector vad;
    if (run_mode == RunMode::VAD) {
        // 如果麦克风收音很小，可以把 QUALITY 改成 LOW_QUALITY
        if (!vad.init(AudioFormat::asr_rate, VADDetector::VADMode::QUALITY)) {
            std::cerr << "VAD 初始化失败，回退到手动模式" << std::endl;
            run_mode = RunMode::MANUAL;
        } else {
            // 【关键调整1】语音确认时长：默认 450ms（含能量预过滤后更合理）
            // 原始设为 100ms 太容易误触发，现改为 450ms
            vad.setSpeechConfirmMs(450);

            // 【关键调整2】静音超时时长：默认 800ms，说话稍微停顿就会切断，改为 1200ms
            vad.setSilenceTimeoutMs(1200);

            // 【关键调整3】启用能量预过滤，防止噪声误触发
            // 默认已启用，此处显式设置参数以便调优
            vad.setEnergyFilterEnabled(true);
            vad.setEnergyThreshold(0.012f);      // 绝对最低 RMS ≈ -38 dBFS
            vad.setEnergySNRThreshold(2.5f);     // 噪声底 × 2.5 作为有效阈值
        }
    }

    // 与主流程 vad 互不干扰，各自维护独立的状态机
    VADDetector barge_in_vad;
    if (run_mode == RunMode::VAD) {
        barge_in_vad.init(AudioFormat::asr_rate, VADDetector::VADMode::AGGRESSIVE);
        barge_in_vad.setSpeechConfirmMs(300);       // 打断确认 300ms
        barge_in_vad.setEnergyFilterEnabled(true);
        barge_in_vad.setEnergyThreshold(0.015f);    // 打断阈值略高，避免噪声误触发
        barge_in_vad.setEnergySNRThreshold(3.0f);   // 打断 SNR 更严格
    }

    // 3. 加载 ASR
    std::cout << "Loading Whisper (ASR)..." << std::endl;
    ASRContext asr;
    if (!asr.load_model("../models/ggml-tiny.bin")) return -1;

    // 4. 加载 LLM (Qwen3.5-0.8B)
    std::cout << "Loading Qwen (LLM)..." << std::endl;
    LLMContext llm;
    if (!llm.load_model("../models/Qwen3.5-0.8B-Q5_K_M.gguf")) return -1;

    // 5. 加载 TTS（使用流水线模式，LLM 生成时 TTS 并行合成）
    std::cout << "Loading Sherpa (TTS)..." << std::endl;
    TTSPipeline tts_pipeline;
    if (!tts_pipeline.init("../models/vits-icefall-zh-aishell3")) {
        std::cerr << "Failed to load TTS model. Check path!" << std::endl;
        return -1;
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
    std::cout << "==========================================\n" << std::endl;

    // ============ 主循环 ============
    bool running = true;
    TestState state = TestState::IDLE;
    std::vector<float> audio_buffer;
    std::string user_text = "";

    // VAD 模式专用状态
    bool vad_confirmed = false;  // 是否已确认语音开始

    // 主流程残留样本缓冲区（跨轮次保留，凑齐 VAD 帧长）
    std::vector<float> vad_residual;

    // VAD 修改：打断检测专用变量
    std::vector<float> barge_in_residual;           // 打断检测残留缓冲区
    std::atomic<bool> barge_in_triggered{false};    // 打断触发标志（原子变量，LLM回调线程安全）

    // 所有 AudioDevice 和 VAD 操作都在主循环中执行，保证线程安全
    std::atomic<bool> barge_in_detected_in_callback{false};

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
                    // ---- 手动模式：等待空格按下 ----
                    if (input == 1) {
                        if (audio_dev.isPlaying()) {
                            audio_dev.stopPlaying();
                        }
                        audio_dev.startRecording();
                        state = TestState::RECORDING;
                        std::cout << "\n[Listening]..." << std::flush;
                    }
                } else {
                    // ---- VAD 模式：录音设备始终运行，持续检测 ----
                    // 首次进入 IDLE 时启动录音设备
                    if (!audio_dev.isRecording()) {
                        if (audio_dev.isPlaying()) {
                            audio_dev.stopPlaying();
                        }
                        audio_dev.startRecording();
                        vad.reset();
                        vad_confirmed = false;
                        audio_buffer.clear();
                        vad_residual.clear();          // P1-3：清理残留缓冲区
                        barge_in_residual.clear();      // VAD 修改：清理打断残留
                        barge_in_triggered = false;     // VAD 修改：重置打断标志
                        barge_in_detected_in_callback = false;  // P0-2：重置回调打断标志
                    }

                    // P1-3 修复：传入 residual_buffer
                    VADPollResult vr = pollVAD(audio_dev, vad, audio_buffer, vad_residual);

                    // 检测到确认语音 → 进入 RECORDING
                    if (vr.speech_confirmed && !vad_confirmed) {
                        vad_confirmed = true;
                        state = TestState::RECORDING;
                        std::cout << "\n[VAD] Speech detected, recording..." << std::flush;
                    }

                    // 手动空格仍可作为 fallback
                    if (input == 1 && !vad_confirmed) {
                        vad_confirmed = true;
                        state = TestState::RECORDING;
                        std::cout << "\n[Listening]..." << std::flush;
                    }
                }
                break;

            // ============================================================
            // RECORDING 状态
            // ============================================================
            case TestState::RECORDING:
                if (run_mode == RunMode::MANUAL) {
                    // ---- 手动模式：等待空格松开 ----
                    if (input == 3) {
                        std::cout << " Done." << std::endl;
                        audio_buffer = audio_dev.fetchRecordedData();
                        audio_dev.stopRecording();

                        // 裁剪首尾静音
                        audio_buffer = VADDetector::trimSilence(
                            audio_buffer, AudioFormat::asr_rate);

                        if (audio_buffer.empty()) {
                            state = TestState::IDLE;
                        } else {
                            state = TestState::RECOGNIZING;
                        }
                    }
                } else {
                    // ---- VAD 模式：持续采集 + 检测端点 ----
                    // P1-3 修复：传入 residual_buffer
                    VADPollResult vr = pollVAD(audio_dev, vad, audio_buffer, vad_residual);

                    // VAD 检测到端点（静音超时）→ 结束录音
                    if (vr.endpoint_detected) {
                        std::cout << " [VAD] Endpoint detected." << std::endl;

                        // 取出环形缓冲区中剩余数据

                        std::vector<float> remaining = audio_dev.fetchRecordedData();
                        audio_buffer.insert(audio_buffer.end(),
                                            remaining.begin(), remaining.end());

                        audio_dev.stopRecording();

                        // 裁剪首尾静音
                        audio_buffer = VADDetector::trimSilence(
                            audio_buffer, AudioFormat::asr_rate);

                        if (audio_buffer.empty()) {
                            state = TestState::IDLE;
                        } else {
                            state = TestState::RECOGNIZING;
                        }
                    }

                    // 手动空格松开仍可作为 fallback
                    if (input == 3) {
                        std::cout << " Done." << std::endl;
                        std::vector<float> remaining = audio_dev.fetchRecordedData();
                        audio_buffer.insert(audio_buffer.end(),
                                            remaining.begin(), remaining.end());
                        audio_dev.stopRecording();

                        audio_buffer = VADDetector::trimSilence(
                            audio_buffer, AudioFormat::asr_rate);

                        if (audio_buffer.empty()) {
                            state = TestState::IDLE;
                        } else {
                            state = TestState::RECOGNIZING;
                        }
                    }
                }
                break;

            // ============================================================
            // RECOGNIZING 状态（两种模式共用）
            // ============================================================
            case TestState::RECOGNIZING:
                {
                    std::cout << "[Recognizing]..." << std::flush;
                    Timer::begin("ASR");
                    user_text = asr.transcribe(audio_buffer);
                    Timer::end("ASR");
                    std::cout << "\r[You]: " << user_text << "               " << std::endl;

                    if (user_text.empty() || user_text.length() < 3) {
                        state = TestState::IDLE;
                    } else {
                        state = TestState::GENERATING;
                    }
                }
                break;

            // ============================================================
            // GENERATING 状态（两种模式共用）
            // ============================================================
            case TestState::GENERATING:
                {
                    std::cout << "[AI]: " << std::flush;

                    std::string sentence_buffer = "";
                    bool is_thinking = false;

                    audio_dev.startPlaying();
                    tts_pipeline.start(audio_dev);

                    // VAD 修改：VAD 模式下，进入 GENERATING 时启动录音设备用于打断检测
                    if (run_mode == RunMode::VAD) {
                        if (!audio_dev.isRecording()) {
                            audio_dev.startRecording();
                        }
                        // P0-1 修复：重置打断检测专用 VAD 实例（而非主流程 vad）
                        barge_in_vad.reset();
                        barge_in_residual.clear();
                        barge_in_triggered = false;
                        barge_in_detected_in_callback = false;
                    }

                    // P0-2 修复：LLM 回调中仅设置标志位，不直接操作 AudioDevice/VAD
                    // 所有 AudioDevice 和 VAD 操作都在主循环中执行，保证线程安全
                    Timer::begin("LLM");
                    llm.generate_response(user_text, [&](std::string token) {
                        // P0-2 修复：回调中仅设置标志位，由主循环执行打断
                        if (run_mode == RunMode::VAD && !barge_in_triggered) {
                            barge_in_detected_in_callback = true;
                        }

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

                        if (is_thinking) {
                            std::cout << token << std::flush;
                        } else {
                            std::cout << token << std::flush;
                            sentence_buffer += token;

                            if (sentence_buffer.find("。") != std::string::npos ||
                                sentence_buffer.find("！") != std::string::npos ||
                                sentence_buffer.find("？") != std::string::npos ||
                                sentence_buffer.find("\n") != std::string::npos ||
                                sentence_buffer.find(".") != std::string::npos ||
                                sentence_buffer.find("!") != std::string::npos ||
                                sentence_buffer.find("?") != std::string::npos) {

                                bool has_valid_char = false;
                                for (char c : sentence_buffer) {
                                    if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
                                        has_valid_char = true;
                                        break;
                                    }
                                }

                                if (has_valid_char) {
                                    tts_pipeline.pushSentence(sentence_buffer);
                                }
                                sentence_buffer.clear();
                            }
                        }
                    });
                    Timer::end("LLM");

                    // P0-2 修复：LLM 生成完成后，在主循环中执行打断检测
                    // 如果回调中检测到用户说话，在此处处理打断
                    if (barge_in_detected_in_callback && !barge_in_triggered) {
                        // 使用独立 VAD 实例进行打断确认
                        if (detectBargeIn(audio_dev, barge_in_vad, barge_in_residual)) {
                            barge_in_triggered = true;
                        }
                    }

                    // VAD 修改：如果被打断，跳过扫尾工作，直接停止
                    if (barge_in_triggered) {
                        std::cout << "\n\033[31m[VAD][BARGE-IN] User interrupted during generation.\033[0m" << std::endl;
                        tts_pipeline.stop();
                        audio_dev.stopRecording();
                        audio_dev.stopPlaying();
                        audio_buffer.clear();
                        vad_residual.clear();
                        barge_in_residual.clear();
                        barge_in_vad.reset();
                        barge_in_triggered = false;
                        barge_in_detected_in_callback = false;
                        state = TestState::IDLE;
                        break;
                    }

                    // 扫尾工作：推送剩余句子，等待 TTS 线程全部合成完毕
                    if (!sentence_buffer.empty()) {
                        tts_pipeline.pushSentence(sentence_buffer);
                    }
                    Timer::begin("TTS-wait");
                    tts_pipeline.finish();
                    Timer::end("TTS-wait");

                    std::cout << "\033[0m" << std::endl;

                    // VAD 修改：GENERATING 结束后停止录音（PLAYBACK 阶段会按需重启）
                    if (run_mode == RunMode::VAD && audio_dev.isRecording()) {
                        audio_dev.stopRecording();
                    }

                    state = TestState::PLAYBACK;
                }
                break;

            // ============================================================
            // PLAYBACK 状态
            // ============================================================
            case TestState::PLAYBACK:
                // 持续检测 TTS 缓冲区是否已经播完
                if (audio_dev.isPlayBufferEmpty()) {
                    audio_dev.stopPlaying();
                    if (run_mode == RunMode::VAD && audio_dev.isRecording()) {
                        audio_dev.stopRecording();
                    }
                    state = TestState::IDLE;
                    break;  // ← 关键：立即跳出，防止下面的 barge-in 块重新启动录音
                }

                // VAD 模式下，播放期间持续检测用户语音打断
                if (run_mode == RunMode::VAD && !barge_in_triggered) {
                    if (!audio_dev.isRecording()) {
                        audio_dev.startRecording();
                        barge_in_vad.reset();
                        barge_in_residual.clear();
                    }

                    if (detectBargeIn(audio_dev, barge_in_vad, barge_in_residual)) {
                        barge_in_triggered = true;
                        std::cout << "\n\033[31m[VAD][BARGE-IN] User interrupted during playback.\033[0m" << std::endl;
                        audio_dev.stopPlaying();
                        audio_dev.stopRecording();
                        audio_buffer.clear();
                        vad_residual.clear();
                        barge_in_residual.clear();
                        barge_in_vad.reset();
                        barge_in_triggered = false;
                        barge_in_detected_in_callback = false;
                        state = TestState::IDLE;
                        break;  // ← 打断后也立即跳出
                    }
                }

                // 空格打断 TTS
                if (input == 1) {
                    audio_dev.stopPlaying();
                    if (run_mode == RunMode::VAD && audio_dev.isRecording()) {
                        audio_dev.stopRecording();
                    }
                    state = TestState::IDLE;
                    break;  // ← 空格打断后也立即跳出
                }
                break;
            }

        // ---- 状态切换计时：每次状态迁移结束旧状态计时并开始新状态计时 ----
        if (state != timed_state) {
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
