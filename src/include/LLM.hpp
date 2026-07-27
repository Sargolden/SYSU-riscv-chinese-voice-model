#pragma once

#include <string>
#include <vector>
#include <functional>
#include "llama.h"

/**
 * @brief llama.cpp 大语言模型封装
 *
 * 加载 GGUF 模型并通过流式回调生成文本，内置 KV Cache 滑动窗口回收。
 */
class LLMContext {
public:
    LLMContext();
    ~LLMContext();

    /**
     * @brief 加载 GGUF 模型
     * @param model_path 模型文件路径
     * @return true 加载成功
     */
    bool load_model(const std::string& model_path);

    /**
     * @brief 流式生成回答
     * @param prompt    输入提示词
     * @param on_token  每生成一个 token 调用一次的回调
     *
     * 回调接收当前生成的 token 字符串，可用于实时输出或推入 TTS 流水线。
     */
    void generate_response(const std::string& prompt, std::function<void(std::string)> on_token);

    /** @brief 获取当前 KV Cache 已使用的 token 数 */
    int get_n_past() const { return n_past; }

private:
    llama_model* model = nullptr;       ///< llama 模型实例
    llama_context* ctx = nullptr;       ///< llama 上下文实例
    llama_sampler* sampler = nullptr;   ///< 采样器实例

    int n_past = 0;                     ///< 已使用的 KV Cache token 数
    int max_context = 4096;             ///< 最大上下文长度

    // 滑动窗口参数
    int sliding_window_reserve = 200;   ///< 为新生成预留的 token 空间
    int sliding_window_keep = 2048;     ///< 滑动窗口保留的最近 token 数

    /**
     * @brief 将字符串转为 token 序列
     * @param text         输入文本
     * @param add_special  是否添加特殊 token（如 BOS）
     * @param parse_special 是否解析特殊 token
     * @return token 序列
     */
    std::vector<llama_token> tokenize(const std::string& text, bool add_special, bool parse_special);

    /**
     * @brief 将单个 token 转为字符串
     * @param token llama token
     * @return 对应的 UTF-8 字符串
     */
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
