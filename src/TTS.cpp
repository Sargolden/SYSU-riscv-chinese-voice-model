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
    
    // 切换模型时一定要去AudioDevice.cpp里把PLAY_RATE也改一下！
    // vits 44100
    // Kokoro 24000

    // 以下是给vits用的代码
    SherpaOnnxOfflineTtsConfig config;
    memset(&config, 0, sizeof(config));

    
    std::string vits_model = model_dir + "/model.onnx";
    std::string vits_lexicon = model_dir + "/lexicon.txt";
    std::string vits_tokens = model_dir + "/tokens.txt";
    std::string vits_dict_dir = model_dir + "/dict";
    
    std::string rule_fst = model_dir + "/date.fst";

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

    // 以下是给kokoro用的代码
    // SherpaOnnxOfflineTtsConfig config;
    // memset(&config, 0, sizeof(config));

    // std::string kokoro_model = model_dir + "/model.onnx"; 

    // std::string kokoro_voices = model_dir + "/voices.bin"; 
    // std::string kokoro_tokens = model_dir + "/tokens.txt";
    
    // std::string kokoro_lexicon = model_dir + "/lexicon-zh.txt," + model_dir + "/lexicon-us-en.txt";
    
    // std::string kokoro_data_dir = model_dir + "/espeak-ng-data";
    // std::string kokoro_dict_dir = model_dir + "/dict";

    // std::string rule_fst = model_dir + "/date-zh.fst"; 

    // config.model.kokoro.model = kokoro_model.c_str();
    // config.model.kokoro.voices = kokoro_voices.c_str();
    // config.model.kokoro.tokens = kokoro_tokens.c_str();
    // config.model.kokoro.lexicon = kokoro_lexicon.c_str();
    // config.model.kokoro.data_dir = kokoro_data_dir.c_str();
    // config.model.kokoro.dict_dir = kokoro_dict_dir.c_str();

    // 根据硬件配置线程数
    config.model.num_threads = 2;
    config.model.debug = 0;
    
    // 将规则挂载到配置中
    config.rule_fsts = rule_fst.c_str(); 
    config.max_num_sentences = 1;

    tts = SherpaOnnxCreateOfflineTts(&config);
    if (!tts) {
        std::cerr << "TTS Error: Failed to create Sherpa-onnx Kokoro TTS." << std::endl;
        return false;
    }
    return true;
}

std::vector<float> TTSContext::synthesize(const std::string& text) {
    if (!tts || text.empty()) return {};

    const SherpaOnnxGeneratedAudio* audio = SherpaOnnxOfflineTtsGenerate(tts, text.c_str(), 1, 1.0f);
    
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