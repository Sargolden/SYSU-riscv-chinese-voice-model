#include "ASR.hpp"

ASRContext::ASRContext() {
    // 构造函数
}

ASRContext::~ASRContext() {
    if (ctx) {
        whisper_free(ctx);
    }
}

bool ASRContext::load_model(const std::string& model_path) {
    // 1. 初始化 Whisper 上下文
    // 这里的 whisper_init_from_file 会自动处理 mmap，加载速度很快

    whisper_context_params cparams = whisper_context_default_params();
    ctx = whisper_init_from_file_with_params(model_path.c_str(), cparams);
    
    if (ctx == nullptr) {
        std::cerr << "Failed to load whisper model from " << model_path << std::endl;
        return false;
    }

    // 2. 配置默认推理参数
    // WHISPER_SAMPLING_GREEDY 通常比 BEAM_SEARCH 更快，适合实时交互
    wparams = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    
    wparams.print_progress = false; // 不打印进度条
    wparams.print_special = false;  // 不打印 <SOT> 等特殊符号
    wparams.print_realtime = false; 
    
    // 设置语言，设置成 "auto" 让它自动识别，或者强制 "zh" (中文)
    wparams.language = "auto"; 
    
    // 启用单片段模式（因为我们是一句话一句话录的）
    wparams.single_segment = true; 

    return true;
}

std::string ASRContext::transcribe(const std::vector<float>& audio_data) {
    if (!ctx) {
        return "Error: Model not loaded.";
    }

    if (audio_data.empty()) {
        return "";
    }

    // 3. 执行推理 (这是一个阻塞操作，可能会花几百毫秒到几秒)
    // whisper_full 接收原始 float 数据
    if (whisper_full(ctx, wparams, audio_data.data(), audio_data.size()) != 0) {
        return "Error: Transcription failed.";
    }

    // 4. 获取结果
    // Whisper 可能会把一句话分成几个 segment，我们需要拼接起来
    std::string result = "";
    const int n_segments = whisper_full_n_segments(ctx);
    for (int i = 0; i < n_segments; ++i) {
        const char* text = whisper_full_get_segment_text(ctx, i);
        result += text;
    }

    return result;
}