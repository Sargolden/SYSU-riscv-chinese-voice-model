#include "LLM.hpp"
#include <iostream>
#include <cstring>
#include <algorithm>

LLMContext::LLMContext() {
    llama_backend_init();
}

LLMContext::~LLMContext() {
    if (sampler) llama_sampler_free(sampler);
    if (ctx) llama_free(ctx);
    if (model) llama_model_free(model);
    llama_backend_free();
}

bool LLMContext::load_model(const std::string& model_path) {
    llama_model_params model_params = llama_model_default_params();
    model = llama_model_load_from_file(model_path.c_str(), model_params);
    if (!model) {
        std::cerr << "LLM Error: Failed to load model from " << model_path << std::endl;
        return false;
    }

    llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = max_context;
    ctx_params.n_threads = 4;

    ctx = llama_init_from_model(model, ctx_params);
    if (!ctx) return false;

    sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(sampler, llama_sampler_init_temp(0.7f));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_p(0.9f, 1));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_k(40));
    llama_sampler_chain_add(sampler, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));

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
    int total_needed = n_past + tokens_to_add + sliding_window_reserve;

    if (total_needed <= max_context) {
        return;  // 还有空间，无需回收
    }

    if (n_past <= sliding_window_keep) {
        // 当前上下文已经很短了，无法再裁剪，只能清空重来
        std::cout << "\n\033[33m[System: Memory Full. Resetting KV Cache...]\033[0m\n" << std::endl;
        llama_memory_seq_rm(llama_get_memory(ctx), -1, -1, -1);
        n_past = 0;
        return;
    }

    // 需要丢弃的 token 数
    int discard = n_past - sliding_window_keep;

    std::cout << "\n\033[33m[System: KV Cache sliding window evict, discarding "
              << discard << " tokens, keeping " << sliding_window_keep << "]\033[0m\n" << std::endl;

    // 删除最早的 discard 个 token 的 KV Cache
    llama_memory_seq_rm(llama_get_memory(ctx), 0, 0, discard);

    // 将剩余的 KV Cache 从位置 [discard, n_past) 平移到 [0, n_past - discard)
    // 注意：llama_memory_seq_shift 的参数是 (memory, seq_id, p0, p1, delta)
    // p0=discard, p1=n_past, delta=-discard
    llama_memory_seq_cp(llama_get_memory(ctx), 0, 0, discard, n_past - discard);

    // 更新写指针
    n_past = sliding_window_keep;
}

void LLMContext::generate_response(const std::string& prompt, std::function<void(std::string)> on_token) {
    if (!ctx || !model) return;

    std::string formatted_prompt;
    bool add_special = false;

    // --- 1. 记忆路由逻辑 (Memory Routing) ---
    if (n_past == 0) {
        // 第一轮对话：冷启动，需要加载 System Prompt
        // 使用 Qwen3.5 chat_template 的 enable_thinking=false 格式：assistant 开头放空 <think></think>，跳过思考
        formatted_prompt = "<|im_start|>system\n你叫做小萨，是用户的生活朋友,问题的回答都遵循中国大陆的标准。请简短地完全使用中文回答用户的问题，语言口语化，输出的数字全部采用中文数字，不使用阿拉伯数字，不使用表情符号如emoji等。请务必极度精简你的答案。<|im_end|>\n<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n";
        add_special = true;
    } else {
        // 后续对话：热运行中，只需追加新的 User Prompt
        formatted_prompt = "<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n";
        add_special = false;
    }

    std::vector<llama_token> tokens = tokenize(formatted_prompt, add_special, true);

    // KV Cache 滑动窗口回收（在 decode 之前检查）
    sliding_window_evict(tokens.size());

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

    while (true) {
        // 解码当前的 batch
        if (llama_decode(ctx, batch) != 0) break;

        // 更新写指针
        n_past += batch.n_tokens;

        llama_token new_token_id = llama_sampler_sample(sampler, ctx, batch.n_tokens - 1);

        // 遇到结束符，跳出。结束符不进入 KV cache。
        if (llama_vocab_is_eog(vocab, new_token_id)) {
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

        // 双重保险，防止模型抽风无限生成超过上限
        if (n_past > max_context - 10) break;
    }

    llama_batch_free(batch);
}
