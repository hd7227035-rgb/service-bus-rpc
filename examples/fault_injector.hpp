#pragma once
// 演示节点故障/延迟注入器（仅用于毕业设计“自适应选路对照实验”，不影响核心框架代码）
#include "source/metrics/collector.hpp"
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <jsoncpp/json/json.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <thread>

namespace myrpc::demo {
class FaultInjector {
public:
    explicit FaultInjector(int rpc_port) : rpc_port_(rpc_port) {}

    void setCollector(std::shared_ptr<metrics::Collector> collector) {
        collector_ = std::move(collector);
    }
    void setConfig(int delay_ms, int fail_rate) {
        delay_ms_.store(std::max(0, std::min(delay_ms, 2000)));
        fail_rate_.store(std::max(0, std::min(fail_rate, 100)));
    }
    int delayMs() const { return delay_ms_.load(); }
    int failRate() const { return fail_rate_.load(); }

    // 返回 false 表示本次请求被注入故障，应返回内部错误
    bool beforeExecute() const {
        int delay = delay_ms_.load();
        if (delay > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        }
        int rate = fail_rate_.load();
        if (rate > 0) {
            thread_local std::mt19937 rng(std::random_device{}());
            if (std::uniform_int_distribution<int>(1, 100)(rng) <= rate) {
                return false;
            }
        }
        return true;
    }

    void startControlHttp() {
        int admin_port = rpc_port_ + 11000;
        if (admin_port > 65535) return;
        std::thread([this, admin_port]() {
            try {
                namespace beast = boost::beast;
                namespace http = beast::http;
                using tcp = boost::asio::ip::tcp;
                boost::asio::io_context ioc;
                tcp::acceptor acceptor(ioc, {boost::asio::ip::make_address("127.0.0.1"),
                                             static_cast<unsigned short>(admin_port)});
                for (;;) {
                    tcp::socket socket(ioc);
                    acceptor.accept(socket);
                    std::thread([this, socket = std::move(socket)]() mutable {
                        try {
                            beast::tcp_stream stream(std::move(socket));
                            stream.expires_after(std::chrono::seconds(3));
                            beast::flat_buffer buffer;
                            http::request_parser<http::string_body> parser;
                            parser.body_limit(2048);
                            http::read(stream, buffer, parser);
                            const auto& req = parser.get();
                            http::response<http::string_body> res{http::status::ok, req.version()};
                            res.set(http::field::content_type, "application/json; charset=utf-8");
                            res.keep_alive(false);
                            std::string path(req.target());
                            if (path == "/fault" && req.method() == http::verb::get) {
                                Json::Value out(Json::objectValue);
                                out["port"] = rpc_port_;
                                out["delay_ms"] = delayMs();
                                out["fail_rate"] = failRate();
                                out["mode"] = failRate() > 0 ? "failing" : (delayMs() > 0 ? "slow" : "normal");
                                out["metrics"] = metricsSummaryJson();
                                Json::StreamWriterBuilder w; w["indentation"] = "";
                                res.body() = Json::writeString(w, out);
                            } else if (path == "/metrics" && req.method() == http::verb::get) {
                                Json::Value out = metricsSummaryJson();
                                out["port"] = rpc_port_;
                                Json::StreamWriterBuilder w; w["indentation"] = "";
                                res.body() = Json::writeString(w, out);
                            } else if (path == "/fault" && req.method() == http::verb::post) {
                                Json::Value body;
                                Json::CharReaderBuilder r;
                                std::istringstream in(req.body());
                                std::string errs;
                                if (!Json::parseFromStream(r, in, &body, &errs) || !body.isObject()) {
                                    res.result(http::status::bad_request);
                                    res.body() = "{\"error\":\"invalid body\"}";
                                } else {
                                    setConfig(body.get("delay_ms", 0).asInt(), body.get("fail_rate", 0).asInt());
                                    Json::Value out(Json::objectValue);
                                    out["ok"] = true;
                                    out["port"] = rpc_port_;
                                    out["delay_ms"] = delayMs();
                                    out["fail_rate"] = failRate();
                                    out["mode"] = failRate() > 0 ? "failing" : (delayMs() > 0 ? "slow" : "normal");
                                    Json::StreamWriterBuilder w; w["indentation"] = "";
                                    res.body() = Json::writeString(w, out);
                                }
                            } else {
                                res.result(http::status::not_found);
                                res.body() = "{\"error\":\"not found\"}";
                            }
                            res.prepare_payload();
                            http::write(stream, res);
                        } catch (const std::exception&) {}
                    }).detach();
                }
            } catch (const std::exception&) {}
        }).detach();
    }

private:
    Json::Value metricsSummaryJson() const {
        Json::Value summary(Json::objectValue);
        double total_qps = 0.0;
        double weighted_lat = 0.0;
        double max_p99 = 0.0;
        uint64_t total_calls = 0;
        uint64_t success_calls = 0;
        Json::Value methods(Json::objectValue);
        if (collector_) {
            for (const auto& [name, st] : collector_->snapshot()) {
                Json::Value m(Json::objectValue);
                m["total"] = Json::UInt64(st.total);
                m["success"] = Json::UInt64(st.success);
                m["avg_ms"] = st.avg_ms;
                m["qps_60s"] = st.qps_60s;
                m["p99_ms"] = st.p99_ms;
                methods[name] = m;
                total_qps += st.qps_60s;
                weighted_lat += st.avg_ms * static_cast<double>(st.total);
                max_p99 = std::max(max_p99, st.p99_ms);
                total_calls += st.total;
                success_calls += st.success;
            }
        }
        summary["qps_60s"] = total_qps;
        summary["avg_ms"] = total_calls > 0 ? (weighted_lat / static_cast<double>(total_calls)) : 0.0;
        summary["p99_ms"] = max_p99;
        summary["total_calls"] = Json::UInt64(total_calls);
        summary["success_calls"] = Json::UInt64(success_calls);
        summary["methods"] = methods;
        return summary;
    }

    int rpc_port_;
    std::atomic<int> delay_ms_{0};
    std::atomic<int> fail_rate_{0};
    std::shared_ptr<metrics::Collector> collector_;
};
} // namespace myrpc::demo
