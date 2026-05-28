#include "TTS.hpp"
#include "AudioDevice_v2.1.hpp"
#include <iostream>
#include <cstring>
#include <chrono>

// ============================================================
// TTSContext 实现
// ============================================================

TTSContext::TTSContext() {}

TTSContext::~TTSContext() {
    if (tts) {
        SherpaOnnxDestroyOfflineTts(tts);
        tts = nullptr;
    }
}

bool TTSContext::load_model(const std::string& model_dir) {
    // 切换模型时一定要去AudioDevice.cpp里把PLAY_RATE也改一下！
    // vits 44100
    // Kokoro 24000

    SherpaOnnxOfflineTtsConfig config;
    memset(&config, 0, sizeof(config));

    std::string kokoro_model = model_dir + "/model.int8.onnx";
    std::string kokoro_voices = model_dir + "/voices.bin";
    std::string kokoro_tokens = model_dir + "/tokens.txt";
    std::string kokoro_lexicon = model_dir + "/lexicon-zh.txt," + model_dir + "/lexicon-gb-en.txt,"+ model_dir + "/lexicon-us-en.txt";

    std::string kokoro_data_dir = model_dir + "/espeak-ng-data";
    std::string kokoro_dict_dir = model_dir + "/dict";
    std::string rule_fst = model_dir + "/date-zh.fst,"+ model_dir + "/number-zh.fst,"+ model_dir + "/phone-zh.fst";
    config.model.kokoro.model = kokoro_model.c_str();
    config.model.kokoro.voices = kokoro_voices.c_str();
    config.model.kokoro.tokens = kokoro_tokens.c_str();
    config.model.kokoro.lexicon = kokoro_lexicon.c_str();
    config.model.kokoro.data_dir = kokoro_data_dir.c_str();
    config.model.kokoro.dict_dir = kokoro_dict_dir.c_str();
        
    // 根据硬件配置线程数
    config.model.num_threads = 4;
    config.model.debug = 0;

    // 生成规则
    config.rule_fsts = rule_fst.c_str();
    config.max_num_sentences = 1;

    tts = SherpaOnnxCreateOfflineTts(&config);
    if (!tts) {
        std::cerr << "TTS Error: Failed to create Kokoro TTS." << std::endl;
        return false;
    }
    return true;
}

std::vector<float> TTSContext::synthesize(const std::string& text) {
    if (!tts || text.empty()) return {};

    const SherpaOnnxGeneratedAudio* audio = SherpaOnnxOfflineTtsGenerate(tts, text.c_str(), 12, 1.0f);
    
    if (!audio) {
        std::cerr << "TTS Error: Generation failed." << std::endl;
        return {};
    }

    std::cout << "[TTS] sample_rate=" << audio->sample_rate 
              << " | samples=" << audio->n << std::endl;

    // ====== 调试：保存为立体声 WAV 文件 ======
    {
        FILE* f = fopen("/tmp/tts_debug_stereo.wav", "wb");
        if (f) {
            uint32_t num_channels = 2;
            uint32_t data_size = audio->n * num_channels * sizeof(int16_t);
            uint32_t file_size = 36 + data_size;
            uint16_t one = 1, ch = num_channels;
            uint32_t sr = audio->sample_rate;
            uint32_t byte_rate = sr * num_channels * sizeof(int16_t);
            uint16_t block_align = num_channels * sizeof(int16_t);
            uint16_t bits = 16;
            
            fwrite("RIFF", 1, 4, f);
            fwrite(&file_size, 4, 1, f);
            fwrite("WAVE", 1, 4, f);
            fwrite("fmt ", 1, 4, f);
            uint32_t fmt_size = 16;
            fwrite(&fmt_size, 4, 1, f);
            fwrite(&one, 2, 1, f);
            fwrite(&ch, 2, 1, f);
            fwrite(&sr, 4, 1, f);
            fwrite(&byte_rate, 4, 1, f);
            fwrite(&block_align, 2, 1, f);
            fwrite(&bits, 2, 1, f);
            fwrite("data", 1, 4, f);
            fwrite(&data_size, 4, 1, f);
            
            // float32 → int16，mono→stereo（每个样本复制到 L 和 R）
            for (int i = 0; i < audio->n; i++) {
                float s = audio->samples[i];
                if (s > 1.0f) s = 1.0f;
                if (s < -1.0f) s = -1.0f;
                int16_t s16 = (int16_t)(s * 32767.0f);
                fwrite(&s16, 2, 1, f);  // L
                fwrite(&s16, 2, 1, f);  // R
            }
            fclose(f);
            std::cout << "[TTS] 已保存立体声调试WAV: /tmp/tts_debug_stereo.wav" << std::endl;
        }
    }
    // ====== 调试结束 ======

    std::vector<float> result(audio->samples, audio->samples + audio->n);
    SherpaOnnxDestroyOfflineTtsGeneratedAudio(audio);
    return result;
}


// ============================================================
// TTSPipeline 实现
// ============================================================

TTSPipeline::TTSPipeline() {}

TTSPipeline::~TTSPipeline() {
    stop();
}

bool TTSPipeline::init(const std::string& model_dir) {
    return tts_ctx_.load_model(model_dir);
}

void TTSPipeline::start(AudioDevice& audio_dev) {
    audio_dev_ = &audio_dev;
    running_ = true;

    // 清空残留队列
    {
        std::lock_guard<std::mutex> lk(sentence_mtx_);
        while (!sentence_queue_.empty()) sentence_queue_.pop();
    }

    tts_thread_ = std::thread(&TTSPipeline::ttsWorker, this);
}

void TTSPipeline::pushSentence(const std::string& sentence) {
    {
        std::unique_lock<std::mutex> lk(sentence_mtx_);
        // 有界队列：如果满了就等待 TTS 线程消费
        sentence_cv_.wait(lk, [this]() {
            return sentence_queue_.size() < MAX_SENTENCE_QUEUE_SIZE || !running_;
        });

        if (!running_) return;

        sentence_queue_.push(sentence);
    }
    sentence_cv_.notify_one();
}

void TTSPipeline::finish() {
    // 推入结束标记
    {
        std::lock_guard<std::mutex> lk(sentence_mtx_);
        sentence_queue_.push(END_MARKER);
    }
    sentence_cv_.notify_one();

    // 等待 TTS 线程处理完所有句子
    if (tts_thread_.joinable()) {
        tts_thread_.join();
    }
}

void TTSPipeline::stop() {
    running_ = false;
    sentence_cv_.notify_all();

    if (tts_thread_.joinable()) {
        tts_thread_.join();
    }

    // 清空队列
    {
        std::lock_guard<std::mutex> lk(sentence_mtx_);
        while (!sentence_queue_.empty()) sentence_queue_.pop();
    }

    audio_dev_ = nullptr;
}

void TTSPipeline::ttsWorker() {
    while (running_) {
        std::string sentence;

        // 从句子队列取数据
        {
            std::unique_lock<std::mutex> lk(sentence_mtx_);
            sentence_cv_.wait(lk, [this]() {
                return !sentence_queue_.empty() || !running_;
            });

            if (!running_ && sentence_queue_.empty()) break;

            sentence = std::move(sentence_queue_.front());
            sentence_queue_.pop();
        }
        sentence_cv_.notify_one();  // 通知 pushSentence 队列有空间了

        // 检查结束标记
        if (sentence == END_MARKER) {
            break;
        }

        // 合成音频
        auto t0 = std::chrono::steady_clock::now();
        std::vector<float> audio_data = tts_ctx_.synthesize(sentence);
        auto t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        if (audio_data.empty()) {
            std::cerr << "[TTS Pipeline] Generation failed for: "
                      << sentence << std::endl;
            continue;
        }


          
        double audio_sec = (double)audio_data.size() / AudioFormat::play_channels / AudioFormat::play_rate;
        std::cout << "\033[36m[TTS] \"" << sentence.substr(0, 20)
                  << (sentence.size() > 20 ? "..." : "")
                  << "\" 合成 " << ms << "ms, 音频 " << audio_sec << "s"
                  << (ms > audio_sec * 1000 ? " ⚠️慢于实时" : " ✓")
                  << "\033[0m" << std::endl;

        // 直接喂入播放设备的环形缓冲区
        if (audio_dev_) {
            audio_dev_->queueAudio(audio_data);
        }
    }
}
