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
    ctx_params.n_ctx = 4096; 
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

    std::string formatted_prompt = "<|im_start|>system\n你叫做小萨，是用户的生活朋友。请简短但温柔随和而耐心地回答用户的问题，语言口语化，输出的数字全部采用中文数字或英文读法，不使用阿拉伯数字。<|im_end|>\n<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n";
    std::vector<llama_token> tokens = tokenize(formatted_prompt, true, true);

    llama_batch batch = llama_batch_init(512, 0, 1);
    
    // <--- 更新：手动实现 batch_add 的逻辑
    for (size_t i = 0; i < tokens.size(); i++) {
        batch.token[batch.n_tokens] = tokens[i];
        batch.pos[batch.n_tokens] = i;
        batch.n_seq_id[batch.n_tokens] = 1;
        batch.seq_id[batch.n_tokens][0] = 0;
        batch.logits[batch.n_tokens] = false;
        batch.n_tokens++;
    }
    batch.logits[batch.n_tokens - 1] = true; 

    // <--- 更新：使用新的清空缓存 API，-1 表示清空所有序列
    llama_memory_seq_rm(llama_get_memory(ctx), -1, -1, -1);

    int n_cur = batch.n_tokens;
    int max_predict = 4096; 
    const llama_vocab * vocab = llama_model_get_vocab(model); // 提前获取词表

    while (n_cur <= batch.n_tokens + max_predict) {
        if (llama_decode(ctx, batch) != 0) break;

        llama_token new_token_id = llama_sampler_sample(sampler, ctx, batch.n_tokens - 1);

        // <--- 更新：使用新的 EOS 判定 API
        if (llama_vocab_is_eog(vocab, new_token_id)) break;

        std::string piece = token_to_str(new_token_id);
        on_token(piece);

        // <--- 更新：手动清空并添加新 token 到 batch
        batch.n_tokens = 0; 
        batch.token[batch.n_tokens] = new_token_id;
        batch.pos[batch.n_tokens] = n_cur;
        batch.n_seq_id[batch.n_tokens] = 1;
        batch.seq_id[batch.n_tokens][0] = 0;
        batch.logits[batch.n_tokens] = true;
        batch.n_tokens++;
        
        n_cur += 1;
    }

    llama_batch_free(batch);
}