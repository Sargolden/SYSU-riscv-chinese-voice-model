#include <iostream>
#include <thread>
#include <chrono>
#include "AudioDevice.hpp"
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

int main(int argc, char* argv[]) {
    std::cout << "--- Voice Bot (Full Pipeline) ---" << std::endl;
    
    // 1. 初始化音频硬件
    AudioDevice audio_dev;
    if (!audio_dev.init()) return -1;

    // 2. 加载 ASR
    std::cout << "Loading Whisper (ASR)..." << std::endl;
    ASRContext asr;
    if (!asr.load_model("../models/ggml-large-v3-q5_0.bin")) return -1;

    // 3. 加载 LLM
    std::cout << "Loading Qwen (LLM)..." << std::endl;
    LLMContext llm;
    if (!llm.load_model("../models/Qwen3-8B-Q5_K_M.gguf")) return -1;

    // 4. 加载 TTS
    std::cout << "Loading Sherpa-onnx (TTS)..." << std::endl;
    TTSContext tts;
    if (!tts.load_model("../models/kokoro-multi-lang-v1_1")) {
        std::cerr << "Failed to load TTS model. Check path!" << std::endl;
        return -1;
    }

    std::cout << "\n==========================================" << std::endl;
    std::cout << "  System Fully Ready!" << std::endl;
    std::cout << "  Hold [SPACE] to speak. Release to send." << std::endl;
    std::cout << "  Press [ESC] to quit." << std::endl;
    std::cout << "==========================================\n" << std::endl;

    bool running = true;
    TestState state = TestState::IDLE;
    std::vector<float> audio_buffer;
    std::string user_text = "";

    while (running) {
        int input = audio_dev.process_input();
        if (input == 2) running = false;

        switch (state) {
            case TestState::IDLE:
                if (input == 1) {
                    audio_dev.start_recording();
                    state = TestState::RECORDING;
                    std::cout << "\n[Listening]..." << std::flush;
                }
                break;

            case TestState::RECORDING:
                if (input == 3) {
                    std::cout << " Done." << std::endl;
                    audio_buffer = audio_dev.stop_recording();
                    if (audio_buffer.empty()) {
                        state = TestState::IDLE;
                    } else {
                        state = TestState::RECOGNIZING;
                    }
                }
                break;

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

            case TestState::GENERATING:
                {
                    std::cout << "[AI]: " << std::flush;
                    
                    std::string sentence_buffer = "";
                    
                    // 【新增】：状态机标志位，默认不在思考状态
                    bool is_thinking = false; 

                    llm.generate_response(user_text, [&](std::string token) {
                        // --- 1. 状态转移逻辑 (State Transition) ---
                        // 检测是否进入思考状态
                        if (token.find("<think>") != std::string::npos) {
                            is_thinking = true;
                            // 使用 ANSI 转义码，把终端字体变成暗灰色，极其炫酷
                            std::cout << "\033[90m\n[Thinking process...]\n" << std::flush; 
                            return; // 抛弃这个标签 Token，不往下走
                        }
                        // 检测是否退出思考状态
                        if (token.find("</think>") != std::string::npos) {
                            is_thinking = false;
                            // 恢复终端默认颜色，并给出说话提示
                            std::cout << "\033[0m\n[Speaking...]\n" << std::flush; 
                            return; // 抛弃这个标签 Token
                        }

                        // --- 2. 数据路由逻辑 (Data Routing) ---
                        if (is_thinking) {
                            // 正在思考：数据只流向终端显示，绝不流入 TTS 缓冲区
                            std::cout << token << std::flush;
                        } else {
                            // 正常说话：数据流向终端，同时流向 TTS 缓冲区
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
                                    // 只要有一个不是空格、不是换行、不是回车的字符，就认为是有效句子
                                    if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
                                        has_valid_char = true;
                                        break;
                                    }
                                }


                                if (has_valid_char){
                                    std::vector<float> tts_audio = tts.synthesize(sentence_buffer);
                                    if (!tts_audio.empty()) {
                                        audio_dev.play_audio(tts_audio);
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
                            audio_dev.play_audio(tts_audio);
                        }
                    }

                    std::cout << "\033[0m" << std::endl; // 确保最终恢复终端颜色
                    state = TestState::IDLE; 
                }
                break;
            
            case TestState::PLAYBACK:
                state = TestState::IDLE;
                break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return 0;
}