#include "PiperTTS.hpp"
#include <iostream>

TTSContext::TTSContext() {}

TTSContext::~TTSContext() {
    if (synth_) {
        piper_free(synth_);
        synth_ = nullptr;
    }
}

bool TTSContext::load_model(const std::string& model_dir) {
    if (synth_) {
        piper_free(synth_);
        synth_ = nullptr;
    }

    // 拼接 Piper 所需的文件路径
    std::string model_path = model_dir + "/model.onnx";
    std::string espeak_data_path = model_dir + "/espeak-ng-data";

    // 创建 Piper 实例
    // 第二个参数 config_path 传 nullptr，Piper 会自动寻找 model_path + ".json"
    synth_ = piper_create(model_path.c_str(), nullptr, espeak_data_path.c_str());
    
    if (!synth_) {
        std::cerr << "TTS Error: Failed to create Piper synthesizer." << std::endl;
        return false;
    }

    return true;
}

std::vector<float> TTSContext::synthesize(const std::string& text, int speaker_id, float speed) {
    if (!synth_ || text.empty()) return {};

    // 获取默认配置
    piper_synthesize_options opts = piper_default_synthesize_options(synth_);
    
    // 设置参数
    opts.speaker_id = speaker_id;
    
    // 语速转换：Piper 的 length_scale 越大越慢，speed 越大越快
    // 所以 length_scale = 1.0 / speed
    if (speed > 0.0f) {
        opts.length_scale = 1.0f / speed;
    }

    // 启动合成
    int rc = piper_synthesize_start(synth_, text.c_str(), &opts);
    if (rc != PIPER_OK) {
        std::cerr << "TTS Error: piper_synthesize_start failed with code " << rc << std::endl;
        return {};
    }

    // 循环获取音频块，拼装成完整的 vector
    std::vector<float> result;
    piper_audio_chunk chunk;
    
    while (true) {
        rc = piper_synthesize_next(synth_, &chunk);
        
        if (rc < PIPER_OK) {
            std::cerr << "TTS Error: piper_synthesize_next failed with code " << rc << std::endl;
            break;
        }

        // 将当前 chunk 的数据追加到 result 中
        if (chunk.num_samples > 0 && chunk.samples != nullptr) {
            result.insert(result.end(), chunk.samples, chunk.samples + chunk.num_samples);
        }

        // 如果是最后一块，或者 Piper 告知合成完成，退出循环
        if (rc == PIPER_DONE || chunk.is_last) {
            break;
        }
    }

    return result;
}
