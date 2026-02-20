#include "TTS.hpp"
#include <iostream>
#include <cstring>

TTSContext::TTSContext() {}

TTSContext::~TTSContext() {
    if (tts) {
        SherpaOnnxDestroyOfflineTts(tts);
    }
}

bool TTSContext::load_model(const std::string& model_dir) {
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

    // 语速 1.0 (数字越小越快)，说话人 ID 0 (这个模型里有多个发音人，可以填 0 到 217)
    const SherpaOnnxGeneratedAudio* audio = SherpaOnnxOfflineTtsGenerate(tts, text.c_str(), 0, 1.0f);
    
    if (!audio) {
        std::cerr << "TTS Error: Generation failed." << std::endl;
        return {};
    }

    // 把生成的音频数据拷贝到我们自己的 vector 中
    std::vector<float> result(audio->samples, audio->samples + audio->n);
    
    // 释放底层的音频结构体
    SherpaOnnxDestroyOfflineTtsGeneratedAudio(audio);
    
    return result;
}