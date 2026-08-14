#include "ASR.hpp"
#include <cstring>
#include <fstream>
#include <chrono>

// ============================================================
// StreamingASR 实现（sherpa-onnx 流式识别）
// ============================================================

/** @brief 在文件中搜索字节序列（用于探测 ONNX 模型元数据，如 query_head_dims） */
static bool fileContains(const std::string& path, const char* needle) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;

    const size_t nlen = std::strlen(needle);
    std::vector<char> buf(1 << 16);
    std::string carry;  // 跨块保留重叠尾部
    while (f) {
        f.read(buf.data(), buf.size());
        std::streamsize got = f.gcount();
        if (got <= 0) break;
        carry.append(buf.data(), got);
        if (carry.size() > nlen - 1) {
            if (carry.find(needle) != std::string::npos) return true;
            carry.erase(0, carry.size() - (nlen - 1));  // 保留尾部用于跨块匹配
        }
    }
    return false;
}

StreamingASR::StreamingASR() {}

StreamingASR::~StreamingASR() {
    if (barge_stream_) {
        SherpaOnnxDestroyOnlineStream(barge_stream_);
        barge_stream_ = nullptr;
    }
    if (main_stream_) {
        SherpaOnnxDestroyOnlineStream(main_stream_);
        main_stream_ = nullptr;
    }
    if (recognizer_) {
        SherpaOnnxDestroyOnlineRecognizer(recognizer_);
        recognizer_ = nullptr;
    }
}

bool StreamingASR::load_model(const std::string& model_dir) {
    SherpaOnnxOnlineRecognizerConfig config;
    memset(&config, 0, sizeof(config));

    config.feat_config.sample_rate = 16000;
    config.feat_config.feature_dim = 80;
    config.model_config.num_threads = 4;

    // 模型类型探测：目录含 joiner 模型 = transducer zipformer 系列；否则为 paraformer
    // （文件名带 epoch 后缀，int8 优先，回退 fp32）
    const char* enc_names[]  = { "encoder.int8.onnx", "encoder-epoch-99-avg-1.int8.onnx", "encoder.onnx", "encoder-epoch-99-avg-1.onnx" };
    const char* dec_names[]  = { "decoder.int8.onnx", "decoder-epoch-99-avg-1.int8.onnx", "decoder.onnx", "decoder-epoch-99-avg-1.onnx" };
    const char* join_names[] = { "joiner.int8.onnx", "joiner-epoch-99-avg-1.int8.onnx", "joiner.onnx", "joiner-epoch-99-avg-1.onnx" };

    std::string encoder, decoder, joiner;
    std::string tokens_path = model_dir + "/tokens.txt";
    bool is_zipformer = false;
    for (int i = 0; i < 4; ++i) {
        std::string e = model_dir + "/" + enc_names[i];
        std::string d = model_dir + "/" + dec_names[i];
        std::string j = model_dir + "/" + join_names[i];
        if (std::ifstream(e).good() && std::ifstream(d).good()) {
            encoder = e; decoder = d;
            if (std::ifstream(j).good()) {
                joiner = j;
                is_zipformer = true;
            }
            break;
        }
    }
    if (encoder.empty() || decoder.empty()) {
        std::cerr << "StreamingASR Error: 找不到 encoder/decoder onnx 模型于 "
                  << model_dir << std::endl;
        return false;
    }

    if (is_zipformer) {
        // ---- transducer zipformer 系列 ----
        config.model_config.transducer.encoder = encoder.c_str();
        config.model_config.transducer.decoder = decoder.c_str();
        config.model_config.transducer.joiner = joiner.c_str();
        config.model_config.tokens = tokens_path.c_str();
        config.model_config.model_type =
            fileContains(encoder, "query_head_dims") ? "zipformer2" : "zipformer";
        std::cout << "[StreamingASR] 类型: transducer (" << config.model_config.model_type
                  << ")" << std::endl;
    } else {
        // ---- paraformer 流式 ----
        config.model_config.paraformer.encoder = encoder.c_str();
        config.model_config.paraformer.decoder = decoder.c_str();
        config.model_config.tokens = tokens_path.c_str();
        config.model_config.model_type = "paraformer";
        std::cout << "[StreamingASR] 类型: paraformer" << std::endl;
    }

    // greedy_search：zipformer 也支持，paraformer 只支持 greedy_search。
    // modified_beam_search 更准但仅限 transducer 模型。
    if (is_zipformer) {
        config.decoding_method = "modified_beam_search";
        config.max_active_paths = 4;
    } else {
        config.decoding_method = "greedy_search";
        config.max_active_paths = 1;
    }

    // 识别器自带端点检测（与 VAD 端点 OR 使用，加快"说完"判定）
    config.enable_endpoint = 1;
    config.rule1_min_trailing_silence = 2.0f;  // 无有效解码时的静音容忍
    config.rule2_min_trailing_silence = 1.2f;  // 有内容后 1.2s 静音即端点
    config.rule3_min_utterance_length = 0.0f;  // 不按时长截断

    recognizer_ = SherpaOnnxCreateOnlineRecognizer(&config);
    if (!recognizer_) {
        std::cerr << "StreamingASR Error: Failed to create online recognizer. "
                  << "Check model dir: " << model_dir << std::endl;
        return false;
    }

    std::cout << "StreamingASR 加载成功 | " << config.model_config.model_type
              << " | 16kHz | " << config.decoding_method << std::endl;
    return true;
}

void StreamingASR::drain(const SherpaOnnxOnlineStream* stream) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
    while (SherpaOnnxIsOnlineStreamReady(recognizer_, stream) &&
           std::chrono::steady_clock::now() < deadline) {
        SherpaOnnxDecodeOnlineStream(recognizer_, stream);
    }
}

void StreamingASR::beginUtterance() {
    if (main_stream_) {
        SherpaOnnxDestroyOnlineStream(main_stream_);
        main_stream_ = nullptr;
    }
    if (recognizer_) {
        main_stream_ = SherpaOnnxCreateOnlineStream(recognizer_);
    }
}

void StreamingASR::acceptUtterance(const float* samples, int n) {
    if (!recognizer_ || !main_stream_ || !samples || n <= 0) return;
    SherpaOnnxOnlineStreamAcceptWaveform(main_stream_, 16000, samples, n);
}

void StreamingASR::decodeUtterance() {
    if (main_stream_) drain(main_stream_);
}

void StreamingASR::feedUtterance(const float* samples, int n) {
    acceptUtterance(samples, n);
    decodeUtterance();
}

std::string StreamingASR::getPartialText() const {
    if (!recognizer_ || !main_stream_) return "";

    const SherpaOnnxOnlineRecognizerResult* r =
        SherpaOnnxGetOnlineStreamResult(recognizer_, main_stream_);
    if (!r) return "";

    std::string text = r->text ? r->text : "";
    SherpaOnnxDestroyOnlineRecognizerResult(r);
    return text;
}

bool StreamingASR::isEndpoint() const {
    if (!recognizer_ || !main_stream_) return false;
    return SherpaOnnxOnlineStreamIsEndpoint(recognizer_, main_stream_) != 0;
}

std::string StreamingASR::endUtterance() {
    if (!recognizer_ || !main_stream_) return "";

    SherpaOnnxOnlineStreamInputFinished(main_stream_);
    drain(main_stream_);

    const SherpaOnnxOnlineRecognizerResult* r =
        SherpaOnnxGetOnlineStreamResult(recognizer_, main_stream_);
    std::string text = r && r->text ? r->text : "";
    if (r) SherpaOnnxDestroyOnlineRecognizerResult(r);

    SherpaOnnxDestroyOnlineStream(main_stream_);
    main_stream_ = nullptr;
    return text;
}

void StreamingASR::beginBarge() {
    if (barge_stream_) {
        SherpaOnnxDestroyOnlineStream(barge_stream_);
        barge_stream_ = nullptr;
    }
    if (recognizer_) {
        barge_stream_ = SherpaOnnxCreateOnlineStream(recognizer_);
    }
}

void StreamingASR::acceptBarge(const float* samples, int n) {
    if (!recognizer_ || !barge_stream_ || !samples || n <= 0) return;
    SherpaOnnxOnlineStreamAcceptWaveform(barge_stream_, 16000, samples, n);
}

void StreamingASR::decodeBarge() {
    if (barge_stream_) drain(barge_stream_);
}

void StreamingASR::feedBarge(const float* samples, int n) {
    acceptBarge(samples, n);
    decodeBarge();
}

std::string StreamingASR::endBarge() {
    if (!recognizer_ || !barge_stream_) return "";

    SherpaOnnxOnlineStreamInputFinished(barge_stream_);
    drain(barge_stream_);

    const SherpaOnnxOnlineRecognizerResult* r =
        SherpaOnnxGetOnlineStreamResult(recognizer_, barge_stream_);
    std::string text = r && r->text ? r->text : "";
    if (r) SherpaOnnxDestroyOnlineRecognizerResult(r);

    SherpaOnnxDestroyOnlineStream(barge_stream_);
    barge_stream_ = nullptr;
    return text;
}

// ============================================================
// OfflineASR 实现（sherpa-onnx 离线识别，SenseVoice 模型）
// ============================================================

OfflineASR::OfflineASR() {}

OfflineASR::~OfflineASR() {
    if (recognizer_) {
        SherpaOnnxDestroyOfflineRecognizer(recognizer_);
        recognizer_ = nullptr;
    }
}

bool OfflineASR::load_model(const std::string& model_dir, int num_threads,
                            const std::string& provider) {
    std::string model_path = model_dir + "/model.int8.onnx";
    std::string tokens_path = model_dir + "/tokens.txt";

    std::ifstream mf(model_path);
    std::ifstream tf(tokens_path);
    if (!mf.good() || !tf.good()) {
        std::cerr << "OfflineASR Error: 找不到 model.int8.onnx 或 tokens.txt 于 " << model_dir << std::endl;
        return false;
    }

    SherpaOnnxOfflineRecognizerConfig config;
    memset(&config, 0, sizeof(config));

    config.model_config.debug = 0;
    config.model_config.num_threads = num_threads;
    config.model_config.provider = provider.c_str();
    config.model_config.tokens = tokens_path.c_str();
    config.model_config.model_type = "";  // 空 = 自动检测

    config.model_config.sense_voice.model = model_path.c_str();
    config.model_config.sense_voice.language = "zh";
    config.model_config.sense_voice.use_itn = 1;

    recognizer_ = SherpaOnnxCreateOfflineRecognizer(&config);
    if (!recognizer_) {
        std::cerr << "OfflineASR Error: 创建离线识别器失败" << std::endl;
        return false;
    }

    std::cout << "[OfflineASR] SenseVoice 离线模型加载成功 | 语言: zh | ITN: on | provider: " << provider << std::endl;
    return true;
}

std::string OfflineASR::transcribe(const float* samples, int n) {
    if (!recognizer_ || !samples || n <= 0) return "";

    const SherpaOnnxOfflineStream* stream = SherpaOnnxCreateOfflineStream(recognizer_);
    if (!stream) return "";

    SherpaOnnxAcceptWaveformOffline(stream, 16000, samples, n);
    SherpaOnnxDecodeOfflineStream(recognizer_, stream);

    const SherpaOnnxOfflineRecognizerResult* result =
        SherpaOnnxGetOfflineStreamResult(stream);
    std::string text = result && result->text ? result->text : "";
    if (result) SherpaOnnxDestroyOfflineRecognizerResult(result);

    SherpaOnnxDestroyOfflineStream(stream);
    return text;
}
