#pragma once

#include <string>
#include <vector>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <iostream>
#include <algorithm>
#include <cctype>
#include <cstdlib>

/**
 * @brief CPU 亲和性工具（P1-a 线程分核）
 *
 * X60 拓扑：2 簇 × 4 核，每簇独立 1MB L2（lscpu: "L2 cache: 1 MiB (2 instances)"）。
 *
 * 实测结论（2026-08-24，板上 --test-llm 分项计时）：
 * - LLM：默认不绑定。decode 4 线程绑簇(0-3)与不绑同为 ~178ms/tok（调度器
 *   自会归簇）；而 prefill 用 n_threads_batch=8 需要全核——绑 0-3 会把
 *   8 线程挤进 4 核，hybrid 模型（Qwen3.5，SSM 层小算子+频繁屏障）prefill
 *   慢 3.5 倍（12.5s vs 3.6s / 90 token）。仅生产抢核劣化时才设 0-3。
 * - TTS：绑 4-7（簇 1），与 LLM 隔离。ORT 线程池在 init 时创建，需用
 *   ScopedAffinity 守卫 init 使其继承掩码。
 * - 跨簇掩码（如 0-5）绝对禁止：计算线程分散两个 L2，decode 慢 2.5 倍。
 *
 * LLM 计算线程（ggml 一次性线程池 + OpenMP 工作线程）由调用 llama_decode
 * 的线程派生并继承其亲和掩码，因此只需钉住 llm_worker 入口线程。
 *
 * 掩码格式："0-3"、"4-7"、"0,2,4"、"0-3,6"；空串表示禁用（不绑定）。
 * 超出在线 CPU 数的核会被自动剔除；剔除后为空则视为禁用。
 */
namespace affinity {

/** @brief 解析亲和掩码串；空串或非法输入返回空 vector（= 禁用） */
inline std::vector<int> parseRange(const std::string& s) {
    std::vector<int> cores;
    if (s.empty()) return cores;

    const long nproc = sysconf(_SC_NPROCESSORS_ONLN);
    std::string token;
    auto flush = [&]() {
        if (token.empty()) return;
        size_t dash = token.find('-');
        if (dash != std::string::npos) {
            int lo = std::atoi(token.substr(0, dash).c_str());
            int hi = std::atoi(token.substr(dash + 1).c_str());
            if (lo > hi) std::swap(lo, hi);
            for (int c = lo; c <= hi; ++c) {
                if (nproc <= 0 || c < nproc) cores.push_back(c);
            }
        } else {
            int c = std::atoi(token.c_str());
            if (nproc <= 0 || c < nproc) cores.push_back(c);
        }
        token.clear();
    };

    for (char ch : s) {
        if (std::isdigit(static_cast<unsigned char>(ch)) || ch == '-') {
            token += ch;
        } else {
            flush();
        }
    }
    flush();

    // 去重排序
    std::sort(cores.begin(), cores.end());
    cores.erase(std::unique(cores.begin(), cores.end()), cores.end());
    return cores;
}

inline std::string toString(const std::vector<int>& cores) {
    if (cores.empty()) return "(disabled)";
    std::string s;
    for (size_t i = 0; i < cores.size(); ++i) {
        if (i) s += ",";
        s += std::to_string(cores[i]);
    }
    return s;
}

inline bool setAffinity(pthread_t t, const std::vector<int>& cores) {
    if (cores.empty()) return false;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int c : cores) CPU_SET(c, &set);
    if (pthread_setaffinity_np(t, sizeof(set), &set) != 0) return false;
    return true;
}

/** @brief 将当前线程钉到指定核集；cores 为空时不做任何事 */
inline void pinSelf(const std::vector<int>& cores) {
    if (cores.empty()) return;
    if (!setAffinity(pthread_self(), cores)) {
        std::cerr << "[Affinity] 警告: 绑核失败 cores=" << toString(cores) << std::endl;
    }
}

/**
 * @brief 作用域绑核守卫：构造时钉住当前线程，析构时恢复原掩码
 *
 * 用途：包住会派生长生命周期线程池的初始化调用（如 TTS 的 ORT 会话
 * 创建），使派生线程继承受限掩码；初始化结束后主线程恢复全核。
 */
class ScopedAffinity {
public:
    explicit ScopedAffinity(const std::vector<int>& cores) {
        if (cores.empty()) return;
        cpu_set_t set;
        CPU_ZERO(&set);
        for (int c : cores) CPU_SET(c, &set);
        saved_valid_ = (pthread_getaffinity_np(pthread_self(), sizeof(saved_), &saved_) == 0);
        if (pthread_setaffinity_np(pthread_self(), sizeof(set), &set) != 0) {
            std::cerr << "[Affinity] 警告: ScopedAffinity 绑核失败 cores="
                      << toString(cores) << std::endl;
            saved_valid_ = false;
        }
    }
    ~ScopedAffinity() {
        if (saved_valid_) {
            pthread_setaffinity_np(pthread_self(), sizeof(saved_), &saved_);
        }
    }
    ScopedAffinity(const ScopedAffinity&) = delete;
    ScopedAffinity& operator=(const ScopedAffinity&) = delete;

private:
    cpu_set_t saved_{};
    bool saved_valid_ = false;
};

}  // namespace affinity
