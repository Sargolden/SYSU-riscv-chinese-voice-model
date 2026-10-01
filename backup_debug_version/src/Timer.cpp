#include "Timer.hpp"

#include <algorithm>
#include <cstdio>
#include <vector>

std::unordered_map<std::string, std::chrono::steady_clock::time_point> Timer::s_start;
std::unordered_map<std::string, Timer::Stats> Timer::s_stats;
bool Timer::s_reported = false;

void Timer::begin(const std::string& name) {
    s_start[name] = std::chrono::steady_clock::now();
}

void Timer::end(const std::string& name) {
    auto it = s_start.find(name);
    if (it == s_start.end()) return;  // 没有配对的 begin，忽略

    double ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - it->second).count();
    s_start.erase(it);

    Stats& s = s_stats[name];
    s.total_ms += ms;
    s.count    += 1;
    if (ms < s.min_ms) s.min_ms = ms;
    if (ms > s.max_ms) s.max_ms = ms;
}

void Timer::report() {
    if (s_reported) return;
    s_reported = true;

    // 按总耗时降序排列
    std::vector<std::pair<std::string, Stats>> items(s_stats.begin(), s_stats.end());
    std::sort(items.begin(), items.end(),
              [](const auto& a, const auto& b) { return a.second.total_ms > b.second.total_ms; });

    // 若存在 "TOTAL"，以其为基准计算占比
    double base_ms = 0.0;
    for (const auto& kv : items) {
        if (kv.first == "TOTAL") { base_ms = kv.second.total_ms; break; }
    }
    if (base_ms <= 0.0) {
        for (const auto& kv : items) base_ms += kv.second.total_ms;
    }

    std::printf("\n");
    std::printf("==================== Timer Report ====================\n");
    std::printf("%-16s %6s %12s %12s %12s %12s %8s\n",
                "Name", "Count", "Total(s)", "Avg(ms)", "Min(ms)", "Max(ms)", "Pct(%)");
    std::printf("------------------------------------------------------\n");
    for (const auto& kv : items) {
        const Stats& s = kv.second;
        double pct = (base_ms > 0.0 && kv.first != "TOTAL")
                         ? s.total_ms * 100.0 / base_ms : 100.0;
        std::printf("%-16s %6ld %12.3f %12.1f %12.1f %12.1f %7.1f%%\n",
                    kv.first.c_str(), s.count, s.total_ms / 1000.0,
                    s.count > 0 ? s.total_ms / s.count : 0.0,
                    s.count > 0 ? s.min_ms : 0.0, s.max_ms, pct);
    }
    std::printf("======================================================\n");
}
