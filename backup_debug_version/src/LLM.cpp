#include "LLM.hpp"
#include <iostream>
#include <cstring>
#include <chrono>
#include <algorithm>

/**
 * @brief llama.cpp 日志回调：过滤打断（barge-in）期间必然触发的 decode 失败日志。
 *
 * llama_decode 被 abort 回调中断时会输出 ERROR 级别的 graph_compute /
 * process_ubatch / decode 失败消息，这些是打断操作的预期行为，不是真正的错误。
 * 此处将它们降级到静默，其余日志照常输出。
 */
static void llmLogFilter(ggml_log_level level, const char* text, void* /*user_data*/) {
    static const char* skip[] = {
        "graph_compute: ggml_backend_sched_graph_compute_async failed",
        "process_ubatch: failed to compute graph",
        "decode: removing memory module entries",
        "llama_decode: failed to decode, ret =",
    };
    for (const char* s : skip) {
        if (strstr(text, s)) {
            return;  // 打断预期行为，不输出
        }
    }
    // 其余日志原样输出
    fputs(text, level >= GGML_LOG_LEVEL_WARN ? stderr : stdout);
}

LLMContext::LLMContext() {
    llama_backend_init();
    llama_log_set(llmLogFilter, nullptr);
}

/**
 * @brief 构建采样器链（load_model 与 rebuild_context 共用）
 *
 * 性能关键：top_k 必须在 top_p 之前（见函数内注释），否则每 token 要对
 * 248K 全词表做 softmax + partial_sort，在 X60 上是百 ms 级隐性开销。
 */
void LLMContext::init_sampler() {
    sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(sampler, llama_sampler_init_temp(0.2f));

    // 顺序很关键（性能）：top_k 必须在 top_p 之前。top_p 实现的第一步是
    // 对候选全集做 softmax（248K 词表 = 248K 次 expf）再 partial_sort，
    // 在 X60 上每 token 耗上百 ms；先经 top_k(40) 截断后，top_p 的
    // softmax/排序只作用于 40 个元素，开销可忽略。
    llama_sampler_chain_add(sampler, llama_sampler_init_top_k(40));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_p(0.9f, 1));

    // 重复惩罚：抑制小模型在低温度下的病态重复循环（在 top-k 之后生效，只惩罚候选集）
    llama_sampler_chain_add(sampler, llama_sampler_init_penalties(128, 1.25f, 0.0f, 0.0f));

    llama_sampler_chain_add(sampler, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));

    // 注：曾尝试用 logit bias 屏蔽 <think> 强制非思考模式，实测对该模型
    // 行不通——被拒绝输出 think 块后，模型的次优选择是 <|im_end|> 直接
    // 放弃作答（首 token 即 EOG，生成 0 token）。模型会自然输出空
    // think 块 "<think>\n\n</think>" 后正常作答，由上层回调隐藏即可，
    // 代价约 5 个 token。若换 dense 模型（Qwen3-1.7B）可重新评估。
}

LLMContext::~LLMContext() {
    if (sampler) llama_sampler_free(sampler);
    if (ctx) llama_free(ctx);
    if (model) llama_model_free(model);
    llama_backend_free();
}

bool LLMContext::load_model(const std::string& model_path, int n_threads,
                            int n_threads_batch) {
    n_threads_ = n_threads;
    n_threads_batch_ = n_threads_batch;
    llama_model_params model_params = llama_model_default_params();
    model = llama_model_load_from_file(model_path.c_str(), model_params);
    if (!model) {
        std::cerr << "LLM Error: Failed to load model from " << model_path << std::endl;
        return false;
    }

    llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = max_context;
    ctx_params.n_threads = n_threads_;
    n_threads_ = ctx_params.n_threads;
    ctx_params.n_threads_batch = n_threads_batch_;
    ctx_params.type_k = GGML_TYPE_Q8_0;
    ctx_params.type_v = GGML_TYPE_Q8_0;
    ctx_params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;

    ctx = llama_init_from_model(model, ctx_params);
    if (!ctx) return false;

    // Qwen3 系官方非思考开关（chat template 的 enable_thinking=false 等价）：
    // 在 assistant 起始后预填空 think 块 "<think>\n\n</think>\n\n"，模型视为
    // "思考已完成"，直接作答。此前用 system prompt 指令、logit bias 事后
    // 阻止均告失败（见 init_sampler 注释）——模板级预填才是稳定机制。
    // 判定模型是否支持："<think>"/"</think>" 各 tokenize 恰好 1 个 token
    // （词汇表含该特殊 token 时为单 token；否则拆成多个普通 token）。
    // 注意不能用 llama_vocab_is_control——Qwen 系把它们标为 USER_DEFINED。
    {
        const std::vector<llama_token> t1 = tokenize("<think>", false, true);
        const std::vector<llama_token> t2 = tokenize("</think>", false, true);
        if (t1.size() == 1 && t2.size() == 1) {
            no_think_block_ = "<think>\n\n</think>\n\n";
            std::cout << "[LLM] 非思考模式: 预填空 think 块（模板级开关）" << std::endl;
        } else {
            no_think_block_ = "";
        }
        // <|im_start|> token id：作为额外 stop 序列（模型开新 turn 时终止本轮）
        const std::vector<llama_token> ts = tokenize("<|im_start|>", false, true);
        if (ts.size() == 1) {
            im_start_token_ = ts[0];
        }
    }

    std::cout << "[LLM] KV cache: " << ggml_type_name(ctx_params.type_k)
              << " / " << ggml_type_name(ctx_params.type_v)
              << " | flash_attn: on"
              << " | threads: " << n_threads_
              << " (batch: " << n_threads_batch_ << ")" << std::endl;

    init_sampler();

    return true;
}

std::vector<llama_token> LLMContext::tokenize(const std::string& text, bool add_special, bool parse_special) {
    std::vector<llama_token> res(text.size() + (add_special ? 1 : 0));
    const llama_vocab * vocab = llama_model_get_vocab(model);
    int n_tokens = llama_tokenize(vocab, text.c_str(), text.length(), res.data(), res.size(), add_special, parse_special);
    if (n_tokens < 0) {
        res.resize(-n_tokens);
        n_tokens = llama_tokenize(vocab, text.c_str(), text.length(), res.data(), res.size(), add_special, parse_special);
    }
    res.resize(n_tokens);
    return res;
}

std::string LLMContext::token_to_str(llama_token token) {
    char buf[128];
    const llama_vocab * vocab = llama_model_get_vocab(model);
    int n = llama_token_to_piece(vocab, token, buf, sizeof(buf), 0, true);
    if (n < 0) return "";
    return std::string(buf, n);
}

void LLMContext::sliding_window_evict(int tokens_to_add) {
    const int sys_len = static_cast<int>(sys_tokens_.size());

    // 空间足够则无需驱逐
    if (n_past + tokens_to_add + sliding_window_reserve <= max_context) {
        return;
    }

    // 本次需要塞入 tokens_to_add + reserve，可保留的对话长度：
    // 在系统提示固定后，其余空间分配给"对话 + 新输入 + 预留"
    int keep = std::min(sliding_window_keep, max_context - sys_len - tokens_to_add - sliding_window_reserve);

    // 极端情况：连 system + 最小对话都放不下 → 清空 KV 冷启动重建
    if (keep <= 0 || n_past - sys_len <= keep) {
        if (verbose_evict_) {
            std::cout << "\n\033[33m[System: Memory Full. Resetting KV Cache...]\033[0m\n" << std::endl;
        }
        llama_memory_seq_rm(llama_get_memory(ctx), -1, -1, -1);
        n_past = 0;
        return;
    }

    // 丢弃最旧的 (n_past - sys_len - keep) 个对话 token，System Prompt 不动
    const int discard = n_past - sys_len - keep;

    if (verbose_evict_) {
        std::cout << "\n\033[33m[System: KV sliding window evict " << discard
                  << " tokens, keep " << keep << " dialog tokens, "
                  << "system prompt " << sys_len << " pinned]\033[0m\n" << std::endl;
    }

    llama_memory_seq_rm(llama_get_memory(ctx), 0, sys_len, sys_len + discard);
    // 将剩余对话 KV 从 [sys_len+discard, n_past) 平移到 [sys_len, sys_len+keep)
    llama_memory_seq_add(llama_get_memory(ctx), 0, sys_len + discard, n_past, -discard);

    n_past = sys_len + keep;
}

void LLMContext::rebuild_context() {
    // 完全重建 llama_context：混合架构模型（含 recurrent/SSM 层）的循环状态
    // 无法通过 seq_rm 彻底清除，只能重建。sampler 一并重建（干净）。
    if (ctx) {
        llama_free(ctx);
        ctx = nullptr;
    }

    llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = max_context;
    ctx_params.n_threads = n_threads_;
    ctx_params.n_threads_batch = n_threads_batch_;
    ctx_params.type_k = GGML_TYPE_Q8_0;
    ctx_params.type_v = GGML_TYPE_Q8_0;
    ctx_params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;

    ctx = llama_init_from_model(model, ctx_params);
    if (!ctx) {
        std::cerr << "LLM Error: 上下文重建失败" << std::endl;
        return;
    }

    // 重新注册 abort 回调
    llama_set_abort_callback(ctx, [](void* data) -> bool {
        return static_cast<LLMContext*>(data)->stop_requested_.load();
    }, this);

    // 重建 sampler（含 think 屏蔽）
    if (sampler) {
        llama_sampler_free(sampler);
        sampler = nullptr;
    }
    init_sampler();

    n_past = 0;
    std::cout << "\033[33m[System: 解码异常，推理上下文已重建]\033[0m" << std::endl;
}

void LLMContext::generate_response(const std::string& prompt, std::function<void(std::string)> on_token) {
    if (!ctx || !model) return;

    stop_requested_ = false;

    // 注册 abort 回调：decode 过程中周期检查，返回 true 立即中止本次解码
    llama_set_abort_callback(ctx, [](void* data) -> bool {
        return static_cast<LLMContext*>(data)->stop_requested_.load();
    }, this);

    std::string formatted_prompt;
    bool add_special = false;

    // --- 1. 记忆路由逻辑 (Memory Routing) ---
    // 非思考模式：模板级预填空 think 块（no_think_block_，见 load_model），
    // prompt 里不再需要"禁止思考"类指令（实测对 Qwen3 遵循度差且徒增 prefill）
    const std::string sys_prompt =
        "<|im_start|>system\n你是小萨，用户的生活朋友，回答遵循中国大陆标准。"
        "请用口语化中文简短回答，数字用中文数字，不用emoji，答案务必精简。<|im_end|>\n";

    std::vector<llama_token> tokens;
    if (n_past == 0) {
        // 第一轮对话：冷启动，需要加载 System Prompt
        if (sys_tokens_.empty()) {
            // 记录 System Prompt 的 token（含 BOS），后续驱逐时钉在头部
            sys_tokens_ = tokenize(sys_prompt, true, true);
        }
        tokens = sys_tokens_;
        std::vector<llama_token> user_tokens = tokenize(
            "<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n" + no_think_block_,
            false, true);
        tokens.insert(tokens.end(), user_tokens.begin(), user_tokens.end());
    } else {
        // 后续对话：热运行中，只需追加新的 User Prompt
        tokens = tokenize(
            "<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n" + no_think_block_,
            false, true);
    }

    // KV Cache 滑动窗口回收（在 decode 之前检查）
    sliding_window_evict(static_cast<int>(tokens.size()));

    llama_batch batch = llama_batch_init(512, 0, 1);

    // 填入 Batch（带地址偏移）
    for (size_t i = 0; i < tokens.size(); i++) {
        batch.token[batch.n_tokens] = tokens[i];
        batch.pos[batch.n_tokens] = n_past + i;
        batch.n_seq_id[batch.n_tokens] = 1;
        batch.seq_id[batch.n_tokens][0] = 0;
        batch.logits[batch.n_tokens] = false;
        batch.n_tokens++;
    }
    batch.logits[batch.n_tokens - 1] = true;

    const llama_vocab * vocab = llama_model_get_vocab(model);

    // decode 失败标志：中止/异常时 llama.cpp 会回滚 KV（移除 batch 起始后的条目），
    // 而 n_past 无法与之同步——下一轮 M-RoPE 位置检查会失败（X > Y），LLM 瘫痪。
    // 因此 decode 失败必须清空 KV 冷启动重建；仅在解码边界正常停止时可保留 KV。
    bool kv_dirty = false;

    // 分项计时：定位 decode（图计算）与 sample（采样链）的耗时占比
    double prefill_ms = 0;   // 首次 batch（含整段 prompt）
    double decode_ms = 0;    // 后续逐 token 图计算
    double sample_ms = 0;    // 采样链（248K 词表上是隐性大头）
    int n_decoded = 0;

    while (true) {
        // 打断检查：decode 之前（边界停止，KV 完整，可保留多轮记忆）
        if (stop_requested_) break;

        // 解码当前的 batch（abort callback 可中途打断）
        auto t_dec0 = std::chrono::steady_clock::now();
        if (llama_decode(ctx, batch) != 0) {
            kv_dirty = true;  // 中止/失败：KV 已被回滚或部分写入
            break;
        }
        auto t_dec1 = std::chrono::steady_clock::now();

        // 打断检查：decode 之后（边界停止，KV 完整）
        if (stop_requested_) break;

        // 更新写指针
        n_past += batch.n_tokens;

        llama_token new_token_id = llama_sampler_sample(sampler, ctx, batch.n_tokens - 1);
        auto t_smp1 = std::chrono::steady_clock::now();

        if (batch.n_tokens > 1) prefill_ms += std::chrono::duration<double, std::milli>(t_dec1 - t_dec0).count();
        else { decode_ms += std::chrono::duration<double, std::milli>(t_dec1 - t_dec0).count(); ++n_decoded; }
        sample_ms += std::chrono::duration<double, std::milli>(t_smp1 - t_dec1).count();

        // 遇到结束符，跳出。结束符不进入 KV cache。
        if (llama_vocab_is_eog(vocab, new_token_id)) {
            break;
        }

        // 额外 stop 序列：模型偶尔不吐 <|im_end|> 而是直接开新 turn
        // （<|im_start|>），同样视为本轮结束，防止无限制生成
        if (im_start_token_ != LLAMA_TOKEN_NULL && new_token_id == im_start_token_) {
            break;
        }

        std::string piece = token_to_str(new_token_id);
        on_token(piece);

        // 准备预测下一个词
        batch.n_tokens = 0;
        batch.token[batch.n_tokens] = new_token_id;
        batch.pos[batch.n_tokens] = n_past;
        batch.n_seq_id[batch.n_tokens] = 1;
        batch.seq_id[batch.n_tokens][0] = 0;
        batch.logits[batch.n_tokens] = true;
        batch.n_tokens++;

        // 生成硬上限（n_predict）：防偶发长篇（4 tok/s 下每多 20 token ≈ 多 5s）
        if (n_decoded >= max_predict_) {
            break;
        }

        // 双重保险，防止模型抽风无限生成超过上限
        if (n_past > max_context - 10) break;
    }

    llama_batch_free(batch);

    // 分项耗时报告：decode = 图计算，sample = 采样链；两者之和约等于
    // 每 token 延迟（采样链在全词表上的 softmax/排序曾是隐性大头）
    if (n_decoded > 0) {
        const int n_samples = n_decoded + (prefill_ms > 0 ? 1 : 0);
        std::cout << "\n[LLM] 分项耗时: prefill " << prefill_ms << "ms | decode "
                  << decode_ms / n_decoded << "ms/tok | sample "
                  << sample_ms / n_samples << "ms/tok | " << n_decoded << " tok"
                  << " | 理论 " << n_decoded * 1000.0 / (decode_ms + sample_ms)
                  << " tok/s" << std::endl;
    }

    // 解码中止/失败：llama.cpp 的部分 KV 回滚 + seq_rm 清空都无法恢复
    // 混合架构（recurrent/SSM）模型的循环状态，必须完全重建 context
    if (kv_dirty) {
        rebuild_context();
    }
}
