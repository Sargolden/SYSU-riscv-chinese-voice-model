#include "LLM.hpp"
#include <iostream>
#include <cstring>

LLMContext::LLMContext() {
    llama_backend_init();
}

LLMContext::~LLMContext() {
    if (sampler) llama_sampler_free(sampler);
    if (ctx) llama_free(ctx);
    if (model) llama_model_free(model); // <--- 更新为新版 API
    llama_backend_free();
}

bool LLMContext::load_model(const std::string& model_path) {
    llama_model_params model_params = llama_model_default_params();
    // <--- 更新为新版 API
    model = llama_model_load_from_file(model_path.c_str(), model_params);
    if (!model) {
        std::cerr << "LLM Error: Failed to load model from " << model_path << std::endl;
        return false;
    }

    llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = max_context; 
    ctx_params.n_threads = 4; 

    // <--- 更新为新版 API
    ctx = llama_init_from_model(model, ctx_params);
    if (!ctx) return false;

    // <--- 更新为最新的采样器链 API
    sampler = llama_sampler_chain_init(llama_sampler_chain_default_params());
    llama_sampler_chain_add(sampler, llama_sampler_init_temp(0.7f)); 
    llama_sampler_chain_add(sampler, llama_sampler_init_top_p(0.9f, 1));
    llama_sampler_chain_add(sampler, llama_sampler_init_top_k(40));
    llama_sampler_chain_add(sampler, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));

    return true;
}

std::vector<llama_token> LLMContext::tokenize(const std::string& text, bool add_special, bool parse_special) {
    std::vector<llama_token> res(text.size() + (add_special ? 1 : 0));
    // 必须先获取 vocab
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
    // <--- 更新：必须先获取 vocab
    const llama_vocab * vocab = llama_model_get_vocab(model);
    int n = llama_token_to_piece(vocab, token, buf, sizeof(buf), 0, true);
    if (n < 0) return "";
    return std::string(buf, n);
}

void LLMContext::generate_response(const std::string& prompt, std::function<void(std::string)> on_token) {
    if (!ctx || !model) return;

    std::string formatted_prompt;
    bool add_special = false;

    // --- 1. 记忆路由逻辑 (Memory Routing) ---
    if (n_past == 0) {
        // 第一轮对话：冷启动，需要加载 System Prompt
        formatted_prompt = "<|im_start|>system\n你叫做小萨，是用户的生活朋友。请简短但温柔随和而耐心地回答用户的问题，语言口语化，输出的数字全部采用中文数字或英文读法，不使用阿拉伯数字，不使用表情符号如emoji等。请务必极度精简你的思考过程。<|im_end|>\n<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n<think>\n</think>\n";
        add_special = true; 
    } else {
        // 后续对话：热运行中，只需追加新的 User Prompt
        formatted_prompt = "<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n";
        add_special = false;
    }

    std::vector<llama_token> tokens = tokenize(formatted_prompt, add_special, true);

    // 溢出保护 (Overflow Protection) ---
    // 如果累积的记忆（KV Cache）快要超过我们在 init 时设置的 4096 长度上限
    if (n_past + tokens.size() + 200 > max_context) {
        std::cout << "\n\033[33m[System: Memory Full. Resetting KV Cache...]\033[0m\n" << std::endl;
        // 只有在内存快爆了的时候，才迫不得已清空缓存
        llama_memory_seq_rm(llama_get_memory(ctx), -1, -1, -1);
        n_past = 0;                // 指针归零
        // 作为全新的第一轮重新开始
        generate_response(prompt, on_token);
        return;
    }

    llama_batch batch = llama_batch_init(512, 0, 1);
    
    // 填入 Batch (带地址偏移) 
    for (size_t i = 0; i < tokens.size(); i++) {
        batch.token[batch.n_tokens] = tokens[i];
        // 【核心魔法】：新词的绝对物理地址 = 历史词数 (n_past) + 相对偏移量 (i)
        batch.pos[batch.n_tokens] = n_past + i; 
        batch.n_seq_id[batch.n_tokens] = 1;
        batch.seq_id[batch.n_tokens][0] = 0;
        batch.logits[batch.n_tokens] = false;
        batch.n_tokens++;
    }
    batch.logits[batch.n_tokens - 1] = true; 

    // 【重要提示】：把原先写在这里的 llama_memory_seq_rm 删掉了！千万别再清空了！

    const llama_vocab * vocab = llama_model_get_vocab(model);

    while (true) {
        // 解码当前的 batch
        if (llama_decode(ctx, batch) != 0) break;
        
        // 【更新写指针】：解码完成后，KV Cache 被填充了 batch.n_tokens 个数据，指针向后移动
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
        // 新生成的词的位置，就是现在的 n_past 写指针位置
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