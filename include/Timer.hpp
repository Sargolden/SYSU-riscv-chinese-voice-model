#pragma once

#include <chrono>
#include <string>
#include <unordered_map>

/**
 * @brief 全局计时模块
 *
 * 用法：Timer::begin("ASR") ... Timer::end("ASR")  记录一段耗时；
 *       程序退出前调用 Timer::report() 打印统计报告。
 *
 * 同名计时器可重复使用，耗时累加统计（次数/总时长/平均/最小/最大）。
 * 仅限主线程调用，非线程安全。
 */
class Timer {
public:
    /** @brief 单个计时器的统计信息 */
    struct Stats {
        double total_ms = 0.0;  ///< 累计耗时（ms）
        double min_ms   = 1e30; ///< 最小单次耗时（ms）
        double max_ms   = 0.0;  ///< 最大单次耗时（ms）
        long   count    = 0;    ///< 采样次数
    };

    /**
     * @brief 开始（或重新开始）指定名称的计时
     * @param name 计时器名称
     *
     * 与 end(name) 成对使用。
     */
    static void begin(const std::string& name);

    /**
     * @brief 结束指定名称的计时并累加统计
     * @param name 计时器名称
     */
    static void end(const std::string& name);

    /** @brief 打印全部计时数据（整个程序生命周期只打印一次） */
    static void report();

private:
    static std::unordered_map<std::string, std::chrono::steady_clock::time_point> s_start;
    static std::unordered_map<std::string, Stats> s_stats;
    static bool s_reported;
};
