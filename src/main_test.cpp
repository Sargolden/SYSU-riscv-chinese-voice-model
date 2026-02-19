#include <iostream>
#include <thread>
#include <chrono>
#include "AudioDevice.hpp"
#include "ASR.hpp"
#include "LLM.hpp" 

// 扩展状态机，加入生成状态
enum class TestState {
    IDLE,
    RECORDING,
    RECOGNIZING,
    GENERATING, // <--- 新增：大模型正在思考和输出的状态
    PLAYBACK
};

int main(int argc, char* argv[]) {
    std::cout << "--- Voice Bot (ASR + LLM Pipeline Test) ---" << std::endl;
    
    // 1. 初始化硬件 (麦克风和按键)
    AudioDevice audio_dev;
    if (!audio_dev.init()) return -1;

    // 2. 初始化 ASR (加载 Whisper 模型)
    std::cout << "Loading Whisper model..." << std::endl;
    ASRContext asr;
    // 使用 ../models/ 是因为你在 build 目录下运行程序
    if (!asr.load_model("../models/ggml-medium-q5_0.bin")) {
        std::cerr << "Failed to load ASR model!" << std::endl;
        return -1;
    }
    std::cout << "ASR Model loaded." << std::endl;

    // 3. 初始化 LLM (加载大语言模型)
    std::cout << "Loading LLM model..." << std::endl;
    LLMContext llm;
    // 请确保下面这个 gguf 文件名和你下载的 Qwen 模型名字完全一致！
    if (!llm.load_model("../models/Qwen3-4B-Q8_0.gguf")) {
        std::cerr << "Failed to load LLM model!" << std::endl;
        return -1;
    }
    std::cout << "LLM Model loaded. System Fully Ready!" << std::endl;

    std::cout << "------------------------------------------" << std::endl;
    std::cout << "Hold [SPACE] to speak. Release to send." << std::endl;
    std::cout << "Press [ESC] to quit." << std::endl;
    std::cout << "------------------------------------------" << std::endl;

    bool running = true;
    TestState state = TestState::IDLE;
    std::vector<float> audio_buffer;
    std::string user_text = ""; // 用于保存 ASR 识别的结果

    while (running) {
        int input = audio_dev.process_input();
        if (input == 2) running = false; // 捕捉 ESC 键退出

        switch (state) {
            case TestState::IDLE:
                if (input == 1) {
                    audio_dev.start_recording();
                    state = TestState::RECORDING;
                    std::cout << "\n[Recording]..." << std::flush;
                }
                break;

            case TestState::RECORDING:
                if (input == 3) { // 松开空格
                    std::cout << " Done." << std::endl;
                    audio_buffer = audio_dev.stop_recording();
                    
                    if (audio_buffer.empty()) {
                        state = TestState::IDLE;
                    } else {
                        state = TestState::RECOGNIZING; // 音频有效，进入识别态
                    }
                }
                break;

            case TestState::RECOGNIZING:
                {
                    std::cout << "[Recognizing]..." << std::flush;
                    
                    // 调用 Whisper 进行语音转文字
                    user_text = asr.transcribe(audio_buffer);
                    
                    // 覆盖掉 [Recognizing] 提示，打印用户真实说的话
                    std::cout << "\r[User]: " << user_text << "               " << std::endl;

                    // 判断是否听到了有效的声音 (避免只录了噪音)
                    if (user_text.empty() || user_text.length() < 3) {
                        state = TestState::IDLE;
                    } else {
                        state = TestState::GENERATING; // 听清楚了，交给大模型
                    }
                }
                break;

            case TestState::GENERATING:
                {
                    std::cout << "[AI]: " << std::flush;
                    
                    // 调用大模型进行推理，并使用 Lambda 表达式作为回调接收流式 Token
                    llm.generate_response(user_text, [](std::string token) {
                        // 每当 LLM 吐出一个词，就立刻打印到屏幕上
                        std::cout << token << std::flush;
                    });
                    
                    std::cout << std::endl;  // 这句话回答完了，换行
                    state = TestState::IDLE; // 重新回到闲置状态，等待你的下一句语音
                }
                break;
            
            case TestState::PLAYBACK:
                state = TestState::IDLE;
                break;
        }

        // 睡眠 10 毫秒，避免 CPU 核心被 100% 占满
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return 0;
}