#include "ASR.hpp"
#include <cstring>
#include <fstream>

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
