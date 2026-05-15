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

    std::string vits_model = model_dir + "/model.onnx";
    std::string vits_lexicon = model_dir + "/lexicon.txt";
    std::string vits_tokens = model_dir + "/tokens.txt";
    std::string vits_dict_dir = model_dir + "/dict";

    config.model.vits.model = vits_model.c_str();
    config.model.vits.lexicon = vits_lexicon.c_str();
    config.model.vits.tokens = vits_tokens.c_str();
    config.model.vits.dict_dir = vits_dict_dir.c_str();

    // 根据硬件配置线程数
    config.model.num_threads = 2;
    config.model.debug = 0;

    // 生成规则
    config.rule_fsts = "";
    config.max_num_sentences = 1;

    tts = SherpaOnnxCreateOfflineTts(&config);
    if (!tts) {
        std::cerr << "TTS Error: Failed to create Sherpa-onnx TTS." << std::endl;
        return false;
    }
    return true;
}

std::vector<float> TTSContext::synthesize(const std::string& text) {
    if (!tts || text.empty()) return {};

    const SherpaOnnxGeneratedAudio* audio =
        SherpaOnnxOfflineTtsGenerate(tts, text.c_str(), 0, 1.0f);

    if (!audio) {
        std::cerr << "TTS Error: Generation failed." << std::endl;
        return {};
    }

    std::cout << "[TTS] sample_rate=" << audio->sample_rate << " | samples=" << audio->n << std::endl;
        
    // sherpa-onnx TTS 输出单声道，播放设备需要双声道，做 mono→stereo 转换
    std::vector<float> result;
    result.reserve(audio->n * 2);
    for (int i = 0; i < audio->n; ++i) {
        result.push_back(audio->samples[i]);  // L
        result.push_back(audio->samples[i]);  // R
    }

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
