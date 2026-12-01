#pragma once
// 原生 C++ 多线程高并发压测引擎（支持按请求总量 + 按持续时间双模式、200ms 实时采样时序曲线与自适应选路对照实验）
#include "source/client/rpc_client.hpp"
#include "source/database/service_store.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace myrpc::dashboard {

inline std::string nodeStateToString(client::NodeHealthState state) {
    switch (state) {
        case client::NodeHealthState::Healthy: return "healthy";
        case client::NodeHealthState::PendingProbe: return "pending_probe";
        case client::NodeHealthState::CoolingDown: return "cooling_down";
        case client::NodeHealthState::Probing: return "probing";
    }
    return "healthy";
}

inline bool parseRoutingStrategy(const std::string& name, client::RoutingStrategy& out) {
    if (name == "round_robin") { out = client::RoutingStrategy::RoundRobin; return true; }
    if (name == "random") { out = client::RoutingStrategy::Random; return true; }
    if (name == "least_used") { out = client::RoutingStrategy::LeastUsed; return true; }
    if (name == "adaptive") { out = client::RoutingStrategy::Adaptive; return true; }
    return false;
}

struct ConsumerProfile {
    std::string id;
    std::string label;
    std::string role;
};

class BenchmarkRunner {
public:
    BenchmarkRunner(int registry_port, std::shared_ptr<database::ServiceStore> store)
        : registry_port_(registry_port), store_(std::move(store)) {}

    ~BenchmarkRunner() {
        stop_requested_.store(true);
        std::thread to_join;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (coordinator_.joinable()) to_join = std::move(coordinator_);
        }
        if (to_join.joinable()) to_join.join();
    }

    static const std::vector<ConsumerProfile>& profiles() {
        static const std::vector<ConsumerProfile> list = {
            {"gateway-console", "控制台调用端", "debug"},
            {"order-consumer", "订单业务调用端", "service"},
            {"bench-runner", "压测引擎调用端", "benchmark"}
        };
        return list;
    }

    static bool isKnownConsumer(const std::string& id) {
        for (const auto& p : profiles()) if (p.id == id) return true;
        return false;
    }

    static std::string consumerLabel(const std::string& id) {
        for (const auto& p : profiles()) if (p.id == id) return p.label;
        return id;
    }

    std::shared_ptr<client::RpcClient> client(const std::string& client_id = "bench-runner") {
        const std::string key = isKnownConsumer(client_id) ? client_id : "bench-runner";
        std::lock_guard<std::mutex> lock(client_mutex_);
        auto& cli = consumers_[key];
        if (!cli) {
            cli = std::make_shared<client::RpcClient>(true, "127.0.0.1", registry_port_);
        }
        return cli;
    }

    void resetRouting(const std::string& client_id = "") {
        if (!client_id.empty()) {
            if (isKnownConsumer(client_id)) client(client_id)->resetFeedback();
            return;
        }
        std::vector<std::shared_ptr<client::RpcClient>> active;
        {
            std::lock_guard<std::mutex> lock(client_mutex_);
            for (const auto& [id, cli] : consumers_) {
                if (cli) active.push_back(cli);
            }
        }
        for (const auto& cli : active) cli->resetFeedback();
    }

    void requestStop() {
        stop_requested_.store(true);
    }

    Json::Value consumersJson() {
        Json::Value out(Json::arrayValue);
        for (const auto& p : profiles()) {
            auto cli = client(p.id);
            auto fb = cli->feedbackSnapshot();
            struct NodeAgg {
                std::string host;
                int port = 0;
                int methods = 0;
                uint64_t total_calls = 0;
                double lat_sum = 0.0;
                int lat_cnt = 0;
                std::string worst_state = "healthy";
            };
            std::map<std::string, NodeAgg> node_map;
            uint64_t sum_calls = 0;
            int cooling_count = 0;
            for (const auto& [method, items] : fb) {
                for (const auto& item : items) {
                    const std::string key = item.host.first + ":" + std::to_string(item.host.second);
                    auto& agg = node_map[key];
                    agg.host = item.host.first;
                    agg.port = item.host.second;
                    ++agg.methods;
                    agg.total_calls += item.total_calls;
                    sum_calls += item.total_calls;
                    if (item.last_feedback_age_ms >= 0) {
                        agg.lat_sum += item.avg_latency_ms;
                        ++agg.lat_cnt;
                    }
                    const std::string st = nodeStateToString(item.state);
                    if (st == "cooling_down" || st == "pending_probe") ++cooling_count;
                    if (st == "cooling_down") agg.worst_state = "cooling_down";
                    else if (st == "probing" && agg.worst_state != "cooling_down") agg.worst_state = "probing";
                    else if (st == "pending_probe" && agg.worst_state == "healthy") agg.worst_state = "pending_probe";
                }
            }
            Json::Value targets(Json::arrayValue);
            for (const auto& [key, agg] : node_map) {
                Json::Value t(Json::objectValue);
                t["host"] = agg.host;
                t["port"] = agg.port;
                t["methods"] = agg.methods;
                t["total_calls"] = Json::UInt64(agg.total_calls);
                t["avg_latency_ms"] = agg.lat_cnt > 0 ? (agg.lat_sum / agg.lat_cnt) : 0.0;
                t["state"] = agg.worst_state;
                targets.append(t);
            }
            Json::Value item(Json::objectValue);
            item["id"] = p.id;
            item["label"] = p.label;
            item["role"] = p.role;
            item["active"] = true;
            item["method_count"] = Json::UInt64(fb.size());
            item["host_count"] = Json::UInt64(node_map.size());
            item["total_calls"] = Json::UInt64(sum_calls);
            item["cooling_count"] = cooling_count;
            item["targets"] = targets;
            out.append(item);
        }
        return out;
    }

    Json::Value feedbackJson(bool persist_snapshot = false, const std::string& filter_client = "") {
        std::vector<std::pair<std::string, std::shared_ptr<client::RpcClient>>> targets;
        if (!filter_client.empty() && isKnownConsumer(filter_client)) {
            targets.emplace_back(filter_client, client(filter_client));
        } else {
            for (const auto& p : profiles()) {
                targets.emplace_back(p.id, client(p.id));
            }
        }
        std::vector<Json::Value> row_list;
        for (const auto& [cid, cli] : targets) {
            auto fb = cli->feedbackSnapshot();
            for (const auto& [method, items] : fb) {
                for (const auto& item : items) {
                    Json::Value row(Json::objectValue);
                    const std::string state_str = nodeStateToString(item.state);
                    row["client_id"] = cid;
                    row["client_label"] = consumerLabel(cid);
                    row["method"] = method;
                    row["host"] = item.host.first;
                    row["port"] = item.host.second;
                    row["avg_latency_ms"] = item.avg_latency_ms;
                    row["failure_rate"] = item.failure_rate;
                    row["consecutive_failures"] = item.consecutive_failures;
                    row["inflight"] = item.inflight;
                    row["total_calls"] = Json::UInt64(item.total_calls);
                    row["success_calls"] = Json::UInt64(item.success_calls);
                    row["last_feedback_age_ms"] = Json::Int64(item.last_feedback_age_ms);
                    row["state"] = state_str;
                    row_list.push_back(row);
                    if (persist_snapshot && store_ && item.total_calls > 0) {
                        store_->recordRoutingFeedback(
                            method, item.host, item.avg_latency_ms, item.failure_rate,
                            item.consecutive_failures, item.inflight, state_str,
                            item.total_calls, item.last_feedback_age_ms);
                    }
                }
            }
        }
        std::stable_sort(row_list.begin(), row_list.end(), [](const Json::Value& a, const Json::Value& b) {
            const int64_t age_a = a["last_feedback_age_ms"].asInt64();
            const int64_t age_b = b["last_feedback_age_ms"].asInt64();
            const bool has_a = age_a >= 0;
            const bool has_b = age_b >= 0;
            if (has_a != has_b) return has_a;
            if (has_a && age_a != age_b) return age_a < age_b;
            return false;
        });
        Json::Value rows(Json::arrayValue);
        for (const auto& r : row_list) rows.append(r);
        return rows;
    }

    bool start(const std::string& experiment_name, const std::string& method,
               const Json::Value& params, const std::string& call_type,
               const std::string& routing_name, int concurrency,
               const std::string& mode, int total_requests, int duration_seconds,
               bool reset_before_run, std::string& error_out,
               const std::string& client_id = "bench-runner") {
        if (!client_id.empty() && !isKnownConsumer(client_id)) {
            error_out = "无效的服务调用端标识";
            return false;
        }
        const std::string active_client = client_id.empty() ? "bench-runner" : client_id;
        client::RoutingStrategy strategy;
        if (!parseRoutingStrategy(routing_name, strategy)) {
            error_out = "无效的选路策略";
            return false;
        }
        if (concurrency < 1 || concurrency > 64) {
            error_out = "并发线程数须在 1..64 范围内";
            return false;
        }
        if (mode != "requests" && mode != "duration") {
            error_out = "压测模式须为 requests 或 duration";
            return false;
        }
        if (mode == "requests" && (total_requests < 1 || total_requests > 100000)) {
            error_out = "请求总数须在 1..100000 范围内";
            return false;
        }
        if (mode == "duration" && (duration_seconds < 2 || duration_seconds > 60)) {
            error_out = "持续高压时长须在 2..60 秒范围内";
            return false;
        }
        if (call_type != "sync" && call_type != "future" && call_type != "callback") {
            error_out = "调用方式须为 sync / future / callback";
            return false;
        }

        std::lock_guard<std::mutex> lock(state_mutex_);
        if (running_.load()) {
            error_out = "已有压测任务正在运行，请先停止或等待完成";
            return false;
        }
        if (coordinator_.joinable()) coordinator_.join();

        auto cli = client(active_client);
        if (reset_before_run) {
            cli->resetFeedback();
        }

        running_.store(true);
        stop_requested_.store(false);
        completed_.store(0);
        succeeded_.store(0);
        total_.store(mode == "requests" ? total_requests : 0);
        duration_sec_.store(mode == "duration" ? duration_seconds : 0);
        elapsed_ms_.store(0);
        interval_latency_us_.store(0);
        interval_count_.store(0);
        interval_ok_.store(0);
        mode_ = mode;
        live_timeline_ = Json::Value(Json::arrayValue);

        active_meta_ = Json::Value(Json::objectValue);
        active_meta_["experiment_name"] = experiment_name;
        active_meta_["method"] = method;
        active_meta_["callType"] = call_type;
        active_meta_["routing"] = routing_name;
        active_meta_["clientId"] = active_client;
        active_meta_["mode"] = mode;
        active_meta_["concurrency"] = concurrency;
        active_meta_["total_requests"] = total_requests;
        active_meta_["duration_seconds"] = duration_seconds;

        auto store = store_;

        coordinator_ = std::thread([this, cli, store, active_client, experiment_name, method, params,
                                    call_type, routing_name, strategy, concurrency,
                                    mode, total_requests, duration_seconds]() {
            struct Sample {
                double ms;
                bool ok;
                std::string node;
            };
            std::vector<std::vector<Sample>> buckets(concurrency);
            std::atomic<int> next_idx{0};
            std::atomic<bool> workers_done{false};
            auto wall_start = std::chrono::steady_clock::now();
            auto deadline = wall_start + std::chrono::seconds(duration_seconds);

            // 200ms 实时采样线程：记录压测过程中的瞬时 QPS、平均延迟与成功率曲线
            std::thread sampler([&]() {
                auto prev_time = wall_start;
                while (!workers_done.load(std::memory_order_relaxed)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    auto now = std::chrono::steady_clock::now();
                    double dt = std::chrono::duration<double>(now - prev_time).count();
                    double elapsed = std::chrono::duration<double>(now - wall_start).count();
                    elapsed_ms_.store(static_cast<int64_t>(elapsed * 1000.0), std::memory_order_relaxed);
                    if (dt < 0.05) continue;
                    prev_time = now;

                    uint64_t cnt = interval_count_.exchange(0, std::memory_order_relaxed);
                    uint64_t ok_cnt = interval_ok_.exchange(0, std::memory_order_relaxed);
                    uint64_t lat_us = interval_latency_us_.exchange(0, std::memory_order_relaxed);

                    Json::Value pt(Json::objectValue);
                    pt["elapsed_s"] = std::round(elapsed * 10.0) / 10.0;
                    pt["qps"] = cnt / dt;
                    pt["avg_ms"] = cnt > 0 ? (static_cast<double>(lat_us) / 1000.0 / static_cast<double>(cnt)) : 0.0;
                    pt["success_rate"] = cnt > 0 ? (100.0 * static_cast<double>(ok_cnt) / static_cast<double>(cnt)) : 100.0;
                    pt["completed"] = completed_.load(std::memory_order_relaxed);

                    std::lock_guard<std::mutex> tlock(state_mutex_);
                    if (live_timeline_.size() < 400) live_timeline_.append(pt);
                }
            });

            std::vector<std::thread> workers;
            workers.reserve(concurrency);
            for (int t = 0; t < concurrency; ++t) {
                workers.emplace_back([&, t]() {
                    auto& local = buckets[t];
                    if (mode == "requests") {
                        local.reserve(static_cast<size_t>(total_requests / concurrency + 16));
                    } else {
                        local.reserve(4096);
                    }
                    for (;;) {
                        if (stop_requested_.load(std::memory_order_relaxed)) break;
                        if (mode == "requests") {
                            int idx = next_idx.fetch_add(1, std::memory_order_relaxed);
                            if (idx >= total_requests) break;
                        } else {
                            if (std::chrono::steady_clock::now() >= deadline) break;
                        }

                        Address selected;
                        bool ok = false;
                        auto req_start = std::chrono::steady_clock::now();
                        try {
                            if (call_type == "sync") {
                                Json::Value res;
                                ok = cli->call(method, params, res, selected, strategy);
                            } else if (call_type == "future") {
                                client::RpcCaller::JsonRspFuture fut;
                                if (cli->call(method, params, fut, selected, strategy)) {
                                    if (fut.wait_for(std::chrono::milliseconds(3000)) == std::future_status::ready) {
                                        Json::Value res = fut.get();
                                        ok = !res.isNull();
                                    }
                                }
                            } else {
                                auto prom = std::make_shared<std::promise<bool>>();
                                auto fut = prom->get_future();
                                if (cli->call(method, params, [prom](const Json::Value& v) {
                                        try { prom->set_value(!v.isNull() && !v.empty()); } catch (...) {}
                                    }, selected, strategy)) {
                                    if (fut.wait_for(std::chrono::milliseconds(3000)) == std::future_status::ready) {
                                        ok = fut.get();
                                    }
                                }
                            }
                        } catch (...) {
                            ok = false;
                        }
                        auto req_end = std::chrono::steady_clock::now();
                        double ms = std::chrono::duration<double, std::milli>(req_end - req_start).count();
                        uint64_t us = static_cast<uint64_t>(std::max(0.0, ms * 1000.0));
                        std::string node_key = selected.first.empty()
                            ? "unknown"
                            : (selected.first + ":" + std::to_string(selected.second));
                        local.push_back({ms, ok, std::move(node_key)});

                        completed_.fetch_add(1, std::memory_order_relaxed);
                        if (ok) succeeded_.fetch_add(1, std::memory_order_relaxed);
                        interval_count_.fetch_add(1, std::memory_order_relaxed);
                        if (ok) interval_ok_.fetch_add(1, std::memory_order_relaxed);
                        interval_latency_us_.fetch_add(us, std::memory_order_relaxed);
                    }
                });
            }
            for (auto& w : workers) w.join();
            workers_done.store(true, std::memory_order_relaxed);
            if (sampler.joinable()) sampler.join();

            double wall_sec = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - wall_start).count();
            if (wall_sec < 1e-6) wall_sec = 1e-6;
            elapsed_ms_.store(static_cast<int64_t>(wall_sec * 1000.0), std::memory_order_relaxed);

            size_t actual_total = 0;
            for (const auto& b : buckets) actual_total += b.size();

            std::vector<double> latencies;
            latencies.reserve(actual_total);
            std::map<std::string, int> dist;
            std::map<std::string, int> dist_ok;
            int succ = 0;
            double sum_ms = 0.0;
            for (const auto& bucket : buckets) {
                for (const auto& s : bucket) {
                    latencies.push_back(s.ms);
                    sum_ms += s.ms;
                    if (s.ok) { ++succ; ++dist_ok[s.node]; }
                    ++dist[s.node];
                }
            }

            std::sort(latencies.begin(), latencies.end());
            auto pct = [&](double p) -> double {
                if (latencies.empty()) return 0.0;
                size_t idx = static_cast<size_t>(std::ceil(p * latencies.size()));
                if (idx == 0) idx = 1;
                if (idx > latencies.size()) idx = latencies.size();
                return latencies[idx - 1];
            };

            Json::Value dist_json(Json::objectValue);
            for (const auto& [node, cnt] : dist) {
                Json::Value entry(Json::objectValue);
                entry["total"] = cnt;
                entry["succeeded"] = dist_ok[node];
                dist_json[node] = entry;
            }

            Json::Value final_timeline;
            {
                std::lock_guard<std::mutex> tlock(state_mutex_);
                final_timeline = live_timeline_;
            }

            Json::Value report(Json::objectValue);
            report["experiment_name"] = experiment_name;
            report["clientId"] = active_client;
            report["method"] = method;
            report["callType"] = call_type;
            report["routing"] = routing_name;
            report["mode"] = mode;
            report["concurrency"] = concurrency;
            report["total_requests"] = Json::UInt64(actual_total);
            report["succeeded"] = succ;
            report["failed"] = static_cast<int>(actual_total) - succ;
            report["success_rate"] = actual_total > 0 ? (100.0 * succ / static_cast<double>(actual_total)) : 0.0;
            report["wall_ms"] = wall_sec * 1000.0;
            report["qps"] = static_cast<double>(actual_total) / wall_sec;
            report["avg_ms"] = latencies.empty() ? 0.0 : (sum_ms / latencies.size());
            report["min_ms"] = latencies.empty() ? 0.0 : latencies.front();
            report["max_ms"] = latencies.empty() ? 0.0 : latencies.back();
            report["p50_ms"] = pct(0.50);
            report["p90_ms"] = pct(0.90);
            report["p95_ms"] = pct(0.95);
            report["p99_ms"] = pct(0.99);
            report["distribution"] = dist_json;
            report["timeline"] = final_timeline;

            if (store) {
                store->recordBenchmark(report);
            }
            feedbackJson(true, active_client);

            {
                std::lock_guard<std::mutex> slock(state_mutex_);
                last_report_ = report;
                running_.store(false);
            }
        });
        return true;
    }

    Json::Value status() {
        std::lock_guard<std::mutex> lock(state_mutex_);
        Json::Value out(Json::objectValue);
        int tot = total_.load();
        int comp = completed_.load();
        int dur = duration_sec_.load();
        int64_t elap = elapsed_ms_.load();
        double progress = 0.0;
        if (mode_ == "duration" && dur > 0) {
            progress = std::min(100.0, (static_cast<double>(elap) / (dur * 1000.0)) * 100.0);
        } else if (tot > 0) {
            progress = std::min(100.0, 100.0 * comp / tot);
        }
        out["running"] = running_.load();
        out["mode"] = mode_;
        out["completed"] = comp;
        out["succeeded"] = succeeded_.load();
        out["total"] = tot;
        out["duration_seconds"] = dur;
        out["elapsed_ms"] = Json::Int64(elap);
        out["progress"] = running_.load() ? progress : (last_report_.isNull() ? 0.0 : 100.0);
        out["meta"] = active_meta_;
        out["timeline"] = live_timeline_;
        if (!last_report_.isNull()) out["report"] = last_report_;
        return out;
    }

private:
    int registry_port_;
    std::shared_ptr<database::ServiceStore> store_;
    std::mutex client_mutex_;
    std::map<std::string, std::shared_ptr<client::RpcClient>> consumers_;

    std::mutex state_mutex_;
    std::thread coordinator_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<int> completed_{0};
    std::atomic<int> succeeded_{0};
    std::atomic<int> total_{0};
    std::atomic<int> duration_sec_{0};
    std::atomic<int64_t> elapsed_ms_{0};
    std::atomic<uint64_t> interval_latency_us_{0};
    std::atomic<uint64_t> interval_count_{0};
    std::atomic<uint64_t> interval_ok_{0};
    std::string mode_ = "requests";
    Json::Value active_meta_{Json::objectValue};
    Json::Value live_timeline_{Json::arrayValue};
    Json::Value last_report_{Json::nullValue};
};

} // namespace myrpc::dashboard
