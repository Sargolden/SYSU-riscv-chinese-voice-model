#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>
#include "AudioDevice_v2.1.hpp"
#include "VAD.hpp"
#include "ASR.hpp"
#include "LLM.hpp"
#include "TTS.hpp"

enum class TestState {
    IDLE,
    RECORDING,
    RECOGNIZING,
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

/**
 * @brief 从环形缓冲区中提取数据并逐帧送入 VAD 检测
 *
 * @param audio_dev  音频设备
 * @param vad        VAD 检测器
 * @param out_buffer 输出缓冲区，累积所有采集到的音频数据
 * @return VADDetector::SpeechState 当前 VAD 状态
 */
static VADDetector::SpeechState pollVAD(
    AudioDevice& audio_dev,
    VADDetector& vad,
    std::vector<float>& out_buffer)
{
    // 从环形缓冲区取出当前可用数据
    std::vector<float> chunk = audio_dev.fetchRecordedData();
    if (chunk.empty()) {
        return vad.getSpeechState();
    }

    // 累积到输出缓冲区
    out_buffer.insert(out_buffer.end(), chunk.begin(), chunk.end());

    // 逐帧送入 VAD
    const int frame_samples = vad.getFrameSamples();
    size_t offset = 0;
    while (offset + frame_samples <= chunk.size()) {
        vad.processFrame(chunk.data() + offset, frame_samples);
        offset += frame_samples;
    }

    return vad.getSpeechState();
}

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
        // 如果你的麦克风收音很小，可以把 QUALITY 改成 LOW_QUALITY
        if (!vad.init(AudioFormat::sample_rate, VADDetector::VADMode::QUALITY)) {
            std::cerr << "VAD 初始化失败，回退到手动模式" << std::endl;
            run_mode = RunMode::MANUAL;
        } else {
            // 【关键调整1】缩短语音确认时长：默认 300ms 太难触发，改为 100ms（约3帧）
            // 只要稍微发出点声音，立刻进入 CONFIRMED 状态开始录音
            vad.setSpeechConfirmMs(100); 
            
            // 【关键调整2】延长静音超时时长：默认 800ms，说话稍微停顿就会切断，改为 1200ms
            vad.setSilenceTimeoutMs(1200); 
        }
    }

    // 3. 加载 ASR
    std::cout << "Loading Whisper (ASR)..." << std::endl;
    ASRContext asr;
    if (!asr.load_model("../models/ggml-small-q5_1.bin")) return -1;

    // 4. 加载 LLM
    std::cout << "Loading Qwen (LLM)..." << std::endl;
    LLMContext llm;
    if (!llm.load_model("../models/Qwen3-8B-Q5_K_M.gguf")) return -1;

    // 5. 加载 TTS
    std::cout << "Loading Piper (TTS)..." << std::endl;
    TTSContext tts;
    if (!tts.load_model("../models/vits-melo-tts-zh_en")) {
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
                    }

                    // 从环形缓冲区取数据并送入 VAD
                    VADDetector::SpeechState vs = pollVAD(audio_dev, vad, audio_buffer);

                    // 检测到确认语音 → 进入 RECORDING
                    if (vs == VADDetector::SpeechState::CONFIRMED && !vad_confirmed) {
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
                            audio_buffer, AudioFormat::sample_rate);

                        if (audio_buffer.empty()) {
                            state = TestState::IDLE;
                        } else {
                            state = TestState::RECOGNIZING;
                        }
                    }
                } else {
                    // ---- VAD 模式：持续采集 + 检测端点 ----
                    VADDetector::SpeechState vs = pollVAD(audio_dev, vad, audio_buffer);

                    // VAD 检测到端点（静音超时）→ 结束录音
                    if (vs == VADDetector::SpeechState::ENDPOINT) {
                        std::cout << " [VAD] Endpoint detected." << std::endl;

                        // 取出环形缓冲区中剩余数据
                        std::vector<float> remaining = audio_dev.fetchRecordedData();
                        audio_buffer.insert(audio_buffer.end(),
                                            remaining.begin(), remaining.end());

                        audio_dev.stopRecording();

                        // 裁剪首尾静音
                        audio_buffer = VADDetector::trimSilence(
                            audio_buffer, AudioFormat::sample_rate);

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
                            audio_buffer, AudioFormat::sample_rate);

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
                    user_text = asr.transcribe(audio_buffer);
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
                                    std::vector<float> tts_audio = tts.synthesize(sentence_buffer);
                                    if (!tts_audio.empty()) {
                                        audio_dev.queueAudio(tts_audio);
                                    }
                                }
                                sentence_buffer.clear();
                            }
                        }
                    });

                    // 扫尾工作
                    if (!sentence_buffer.empty()) {
                        std::vector<float> tts_audio = tts.synthesize(sentence_buffer);
                        if (!tts_audio.empty()) {
                            audio_dev.queueAudio(tts_audio);
                        }
                    }

                    std::cout << "\033[0m" << std::endl;

                    state = TestState::PLAYBACK;
                }
                break;

            case TestState::PLAYBACK:
                // 持续检测 TTS 缓冲区是否已经播完
                if (audio_dev.isPlayBufferEmpty()) {
                    // 缓冲区播空了，安全地停止播放设备，切回 IDLE
                    audio_dev.stopPlaying();
                    state = TestState::IDLE;
                }
        
                // 【可选增强】：在播放期间，如果用户按了空格，允许打断 TTS
                if (input == 1) {
                    audio_dev.stopPlaying();
                    state = TestState::IDLE;
                }
                break;
            }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return 0;
}