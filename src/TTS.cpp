#include "TTS.hpp"
#include "AudioDevice.hpp"
#include "FarEndRefBuffer.hpp"
#include "ThreadAffinity.hpp"
#include <exception>
#include <iostream>
#include <cstring>
#include <pthread.h>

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

bool TTSContext::load_model(const std::string& model_dir, int num_threads,
                            const std::string& provider) {
    // 切换模型时一定要去AudioDevice.hpp里把PLAY_RATE也改一下！
    // vits-icefall-zh-aishell3 输出 44100 Hz；原 Kokoro 为 24000 Hz

    try {
        return load_model_impl(model_dir, num_threads, provider);
    } catch (const std::exception& e) {
        // EP 异常会穿过 sherpa-onnx C API 边界（terminate 整个进程），
        // 必须在此接住。实测(2026-08-25): spacemit EP 对 VITS 在 session
        // 创建期即失败（Transpose/Mul/Reshape/Gather 依次 kernel not found，
        // 分区器认领了未实现的内核），故失败时自动回退 cpu
        std::cerr << "[TTS] provider=" << provider << " 加载异常: " << e.what() << std::endl;
        if (provider != "cpu") {
            std::cerr << "[TTS] 回退到 cpu provider 重试..." << std::endl;
            try {
                return load_model_impl(model_dir, num_threads, "cpu");
            } catch (const std::exception& e2) {
                std::cerr << "[TTS] Error: cpu provider 也失败: " << e2.what() << std::endl;
                return false;
            }
        }
        return false;
    }
}

bool TTSContext::load_model_impl(const std::string& model_dir, int num_threads,
                                 const std::string& provider) {

    SherpaOnnxOfflineTtsConfig config;
    memset(&config, 0, sizeof(config));

    std::string vits_model   = model_dir + "/model.onnx";
    std::string vits_lexicon = model_dir + "/lexicon.txt";
    std::string vits_tokens  = model_dir + "/tokens.txt";

    // icefall VITS 使用 lexicon，不需要 espeak-ng data_dir
    config.model.vits.model   = vits_model.c_str();
    config.model.vits.lexicon = vits_lexicon.c_str();
    config.model.vits.tokens  = vits_tokens.c_str();
    config.model.vits.data_dir = "";

    // VITS 默认超参数
    config.model.vits.noise_scale   = 0.667f;
    config.model.vits.noise_scale_w = 0.8f;
    config.model.vits.length_scale  = 1.0f;

    // 根据硬件配置线程数（与 LLM 并行时留出 CPU 余量）
    config.model.num_threads = num_threads;
    config.model.debug = 0;
    config.model.provider = provider.c_str();

    // 文本正则化规则 FST（phone/date/number 顺序与官方示例一致）
    std::string rule_fsts = model_dir + "/phone.fst,"
                          + model_dir + "/date.fst,"
                          + model_dir + "/number.fst";
    config.rule_fsts = rule_fsts.c_str();
    config.max_num_sentences = 1;

    tts = SherpaOnnxCreateOfflineTts(&config);
    if (!tts) {
        std::cerr << "TTS Error: Failed to create VITS TTS." << std::endl;
        return false;
    }
    std::cout << "[TTS] VITS 模型加载成功 | provider=" << provider << std::endl;
    return true;
}

std::vector<float> TTSContext::synthesize(const std::string& text) {
    if (!tts || text.empty()) return {};

    const SherpaOnnxGeneratedAudio* audio = nullptr;
    try {
        // EP 算子不支持时会从 ORT 内部抛出 Ort::Exception（穿过 C API），
        // 不接住会 terminate 整个进程；接住后本句静默跳过，流水线继续
        audio = SherpaOnnxOfflineTtsGenerate(tts, text.c_str(), 12, 1.0f);
    } catch (const std::exception& e) {
        std::cerr << "[TTS] 合成异常(可能为 EP 算子错误): " << e.what() << std::endl;
        return {};
    }

    if (!audio) {
        std::cerr << "TTS Error: Generation failed." << std::endl;
        return {};
    }

    sample_rate_ = audio->sample_rate;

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

bool TTSPipeline::init(const std::string& model_dir, int num_threads,
                       const std::string& provider) {
    return tts_ctx_.load_model(model_dir, num_threads, provider);
}

void TTSPipeline::start(AudioDevice& audio_dev, FarEndRefBuffer* far_end_ref) {
    audio_dev_ = &audio_dev;
    far_end_ref_ = far_end_ref;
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
    far_end_ref_ = nullptr;
}

void TTSPipeline::ttsWorker() {
    pthread_setname_np(pthread_self(), "tts_worker");
    // 分核：TTS 线程钉到独立核集，与 LLM 计算线程组隔离（P1-a）
    affinity::pinSelf(tts_affinity_);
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
        std::vector<float> audio_data = tts_ctx_.synthesize(sentence);

        if (audio_data.empty()) {
            std::cerr << "[TTS Pipeline] Generation failed for: "
                      << sentence << std::endl;
            continue;
        }

        // 直接喂入播放设备的环形缓冲区
        if (audio_dev_) {
            audio_dev_->queueAudio(audio_data);
        }

        if (far_end_ref_) {
            far_end_ref_->push(audio_data, tts_ctx_.getSampleRate());
        }
    }
}
