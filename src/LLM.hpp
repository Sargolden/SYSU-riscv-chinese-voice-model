#pragma once

#include <string>
#include <vector>
#include <functional>
#include "llama.h"

class LLMContext {
public:
    LLMContext();
    ~LLMContext();

    // 加载 GGUF 模型
    bool load_model(const std::string& model_path);

    // 生成回答。使用回调函数 on_token 实现流式输出
    // 比如：每生成一个词，就调用一次 on_token(词)
    void generate_response(const std::string& prompt, std::function<void(std::string)> on_token);

private:
    llama_model* model = nullptr;
    llama_context* ctx = nullptr;
    llama_sampler* sampler = nullptr;

    // 用于记录上下文的变量
    int n_past = 0;
    // 设置最大上下文
    int max_context = 4096;

    // 辅助函数：将字符串转为 token
    std::vector<llama_token> tokenize(const std::string& text, bool add_special, bool parse_special);
    // 辅助函数：将 token 转为字符串
    std::string token_to_str(llama_token token);
};