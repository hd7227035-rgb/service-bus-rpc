#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace myrpc::metrics {
struct MethodStats {
    uint64_t total = 0;
    uint64_t success = 0;
    double avg_ms = 0;
    double qps_60s = 0;
    double p99_ms = 0;
};

// 单把锁保护方法映射与窗口；窗口仅保留最近 60 秒样本，避免无限增长。
class Collector {
public:
    using Clock = std::chrono::steady_clock;
    void record(const std::string& method, double elapsed_ms, bool success) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto& item = methods_[method];
        ++item.total;
        if (success) ++item.success;
        item.elapsed += elapsed_ms;
        item.recent.emplace_back(Clock::now(), elapsed_ms);
        prune(item, Clock::now());
    }
    std::map<std::string, MethodStats> snapshot() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::map<std::string, MethodStats> result;
        auto now = Clock::now();
        for (auto& [name, item] : methods_) {
            prune(item, now);
            MethodStats stats;
            stats.total = item.total;
            stats.success = item.success;
            stats.avg_ms = item.total ? item.elapsed / item.total : 0;
            stats.qps_60s = item.recent.size() / 60.0;
            if (!item.recent.empty()) {
                std::vector<double> samples;
                samples.reserve(item.recent.size());
                for (const auto& entry : item.recent) samples.push_back(entry.second);
                const size_t index = (samples.size() * 99 + 99) / 100 - 1;
                std::nth_element(samples.begin(), samples.begin() + index, samples.end());
                stats.p99_ms = samples[index];
            }
            result.emplace(name, stats);
        }
        return result;
    }
private:
    struct Entry {
        uint64_t total = 0, success = 0;
        double elapsed = 0;
        std::deque<std::pair<Clock::time_point, double>> recent;
    };
    static void prune(Entry& item, Clock::time_point now) {
        while (!item.recent.empty() && now - item.recent.front().first >= std::chrono::seconds(60))
            item.recent.pop_front();
    }
    std::mutex mutex_;
    std::map<std::string, Entry> methods_;
};
} // namespace myrpc::metrics
