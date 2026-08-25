#pragma once

#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include "llama.h"

/**
 * @brief llama.cpp 大语言模型封装
 *
 * 加载 GGUF 模型并通过流式回调生成文本。
 *
 * 多轮记忆：System Prompt 固定在 KV Cache 头部（[0, sys_len)），
 * 滑动窗口驱逐只裁剪旧对话，System Prompt 永不被驱逐。
 * 支持中途打断（requestStop + llama abort callback）。
 */
class LLMContext {
public:
    LLMContext();
    ~LLMContext();

    /**
     * @brief 加载 GGUF 模型
     * @param model_path 模型文件路径
     * @param n_threads 推理线程数（decode）
     * @param n_threads_batch 批处理线程数（prefill）
     * @return true 加载成功
     */
    bool load_model(const std::string& model_path, int n_threads = 4,
                    int n_threads_batch = 8);

    /**
     * @brief 流式生成回答
     * @param prompt    输入提示词
     * @param on_token  每生成一个 token 调用一次的回调
     *
     * 回调接收当前生成的 token 字符串，可用于实时输出或推入 TTS 流水线。
     * 回调在生成线程中执行。
     */
    void generate_response(const std::string& prompt, std::function<void(std::string)> on_token);

    /** @brief 请求停止生成（线程安全，可在任意线程调用） */
    void requestStop() { stop_requested_ = true; }

    /** @brief 是否已请求停止 */
    bool stopRequested() const { return stop_requested_.load(); }

    /** @brief 获取当前 KV Cache 已使用的 token 数 */
    int get_n_past() const { return n_past; }

    /** @brief 设置驱逐日志输出（默认关闭，避免正常对话刷屏） */
    void setVerboseEvict(bool verbose) { verbose_evict_ = verbose; }

    /** @brief 设置单轮生成 token 硬上限（默认 200；防偶发长篇拖慢交互） */
    void setMaxPredict(int n) { max_predict_ = n; }

private:
    llama_model* model = nullptr;       ///< llama 模型实例
    llama_context* ctx = nullptr;       ///< llama 上下文实例
    llama_sampler* sampler = nullptr;   ///< 采样器实例

    int n_past = 0;                     ///< 已使用的 KV Cache token 数
    int max_context = 2048;             ///< 最大上下文长度
    int n_threads_ = 8;                 ///< 推理线程数（context 重建时复用）
    int n_threads_batch_ = 8;           ///< prefill 批处理线程数（context 重建时复用）

    // 滑动窗口参数
    int sliding_window_reserve = 200;   ///< 为新生成预留的 token 空间
    int sliding_window_keep = 1024;     ///< 滑动窗口保留的最近对话 token 数（不含 System Prompt）

    // System Prompt token（首轮记录，钉在 KV 头部永不被驱逐）
    std::vector<llama_token> sys_tokens_;

    // 非思考模式预填块（Qwen3 官方 enable_thinking=false 等价机制）：
    // "<think>\n\n</think>\n\n"，拼在 "<|im_start|>assistant\n" 之后；
    // 模型无 <think> 特殊 token 时为空串（不启用）
    std::string no_think_block_;

    // <|im_start|> 的 token id（额外 stop 序列：模型直接开新 turn 时终止本轮）
    llama_token im_start_token_ = LLAMA_TOKEN_NULL;

    int max_predict_ = 200;             ///< 单轮生成 token 硬上限

    std::atomic<bool> stop_requested_{false};  ///< 停止生成请求标志
    bool verbose_evict_ = false;               ///< 是否打印驱逐日志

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
     * @brief KV Cache 滑动窗口回收（System Prompt 头部固定）
     *
     * 结构：[System Prompt | 最近的对话 | 旧对话...]
     * 空间不足时丢弃最旧的非 System 对话 token，并将剩余对话位置前移，
     * System Prompt 保持原位。
     */
    void sliding_window_evict(int tokens_to_add);

    /**
     * @brief 完全重建推理上下文（llama_context）
     *
     * decode 中止/失败后调用：llama.cpp 的部分 KV 回滚对混合架构模型
     * （含 recurrent/SSM 层）会留下不一致的循环状态，seq_rm 清空也无法
     * 彻底清除，导致下一轮 decode 时 GGML_ASSERT 崩溃。
     * 重建 context 是唯一干净的恢复方式。
     */
    void rebuild_context();

    /** @brief 构建采样器链（load_model 与 rebuild_context 共用；top_k 必须先于 top_p） */
    void init_sampler();
};
