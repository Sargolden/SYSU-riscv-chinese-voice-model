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

    // 获取当前 KV Cache 已使用的 token 数
    int get_n_past() const { return n_past; }

private:
    llama_model* model = nullptr;
    llama_context* ctx = nullptr;
    llama_sampler* sampler = nullptr;

    // 用于记录上下文的变量
    int n_past = 0;
    // 设置最大上下文
    int max_context = 4096;

    // 滑动窗口参数
    int sliding_window_reserve = 200;   // 为新生成预留的空间
    int sliding_window_keep = 2048;     // 滑动窗口保留的最近 token 数

    // 辅助函数：将字符串转为 token
    std::vector<llama_token> tokenize(const std::string& text, bool add_special, bool parse_special);
    // 辅助函数：将 token 转为字符串
    std::string token_to_str(llama_token token);

    /**
     * @brief KV Cache 滑动窗口回收
     *
     * 当 n_past + tokens_to_add 超过 max_context - reserve 时触发。
     * 保留最近 sliding_window_keep 个 token 的 KV Cache，
     * 丢弃更早的部分，并将 n_past 指针调整到保留区域的起始位置。
     */
    void sliding_window_evict(int tokens_to_add);
};
