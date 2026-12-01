#pragma once
// 控制台同源 HTTP API 与静态文件入口；支持服务发现、RPC 调用、主题控制台代理、多线程压测与自适应选路监控。
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include "benchmark_runner.hpp"
#include "node_manager.hpp"
#include "source/client/rpc_client.hpp"
#include "source/database/service_store.hpp"
#include "topic_http.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

namespace myrpc::dashboard {
namespace beast = boost::beast;
namespace http = beast::http;
using Request = http::request<http::string_body>;
using Response = http::response<http::string_body>;
struct RpcResult {
    int status = 502;
    std::string error;
    Json::Value value;
};

using Snapshot = std::function<std::map<std::string, std::set<Address>>()>;
using HealthRecord = std::pair<std::chrono::steady_clock::time_point, int>;
using HealthSnapshot = std::function<std::map<std::string, std::map<Address, HealthRecord>>()>;
using RpcInvoker = std::function<RpcResult(const std::string&, const Json::Value&, const std::string&,
                                           Address&, client::RoutingStrategy)>;
using MultiRpcInvoker = std::function<RpcResult(const std::string&, const std::string&, const Json::Value&,
                                                const std::string&, Address&, client::RoutingStrategy)>;

inline std::string json(const Json::Value& value) {
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, value);
}

inline Response reply(int code, std::string body, std::string type = "application/json; charset=utf-8") {
    Response res{static_cast<http::status>(code), 11};
    res.set(http::field::content_type, type);
    res.set(http::field::cache_control, "no-store");
    res.set("X-Content-Type-Options", "nosniff");
    res.set("Referrer-Policy", "no-referrer");
    res.body() = std::move(body);
    res.prepare_payload();
    return res;
}

inline bool validConsolePost(const Request& req, size_t max_body = 4096) {
    const std::string origin(req[http::field::origin]);
    const std::string host(req[http::field::host]);
    const std::string ctype(req[http::field::content_type]);
    if (ctype.rfind("application/json", 0) != 0 || req["X-Service-Bus-Console"] != "1" ||
        req.body().size() > max_body) {
        return false;
    }
    if (!origin.empty() && origin != "http://" + host) return false;
    if (!host.empty() && host.rfind("127.0.0.1:", 0) != 0 && host.rfind("localhost:", 0) != 0) return false;
    if (req[http::field::sec_fetch_site] != "" && req[http::field::sec_fetch_site] != "same-origin") return false;
    return true;
}

inline bool parseJsonBody(const std::string& raw, Json::Value& out) {
    Json::CharReaderBuilder reader;
    std::istringstream input(raw);
    std::string errors;
    return Json::parseFromStream(reader, input, &out, &errors) && out.isObject();
}

inline Response handle(const Request& req, const std::shared_ptr<database::ServiceStore>& store,
                       const Snapshot& snapshot, const std::string& dist,
                       const HealthSnapshot& health = {}, const RpcInvoker& invoker = {},
                       BenchmarkRunner* bench = nullptr, NodeManager* nodes = nullptr,
                       const MultiRpcInvoker& multi_invoker = {}) {
    const std::string path(req.target());

    // 1. 主题服务端全局控制接口（创建 / 删除 / 发布，无需先选定客户端）
    if (path == "/api/topics/create" || path == "/api/topics/delete" || path == "/api/topics/publish") {
        if (req.method() != http::verb::post) return reply(405, "{\"error\":\"POST required\"}");
        if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin\"}");
        Json::Value body;
        if (!parseJsonBody(req.body(), body) || !body["topic"].isString() ||
            body["topic"].asString().empty() || body["topic"].asString().size() > 128 ||
            (path == "/api/topics/publish" && (!body["message"].isString() || body["message"].asString().size() > 1024))) {
            return reply(400, "{\"error\":\"invalid body\"}");
        }
        std::string target = path == "/api/topics/create" ? "/create-topic"
                           : path == "/api/topics/delete" ? "/delete-topic" : "/publish";
        std::string text;
        if (!topic_http::request(topic_http::topicServerPort(), target, req.body(), text)) {
            return reply(503, "{\"success\":false,\"error\":\"主题服务端未运行\"}");
        }
        return reply(200, text);
    }

    // 2. 主题订阅客户端端口探测与代理
    if (path == "/api/topic-clients" && req.method() == http::verb::get) {
        Json::Value rows(Json::arrayValue), root(Json::objectValue);
        for (int port : topic_http::ports()) {
            std::string text;
            if (!topic_http::request(port, "/status", "", text)) continue;
            Json::Value status;
            if (!parseJsonBody(text, status) ||
                !status["connected"].isBool() || !status["name"].isString()) continue;
            Json::Value item(Json::objectValue);
            item["port"] = port;
            item["name"] = status.get("name", "Client-" + std::to_string(port)).asString();
            item["online"] = status["connected"];
            item["messages"] = status.get("received", 0);
            rows.append(item);
        }
        root["clients"] = rows;
        return reply(200, json(root));
    }
    if (path.rfind("/api/topic-clients/", 0) == 0) {
        auto suffix = path.substr(std::string("/api/topic-clients/").size());
        auto slash = suffix.find('/');
        if (slash == std::string::npos) return reply(404, "{\"error\":\"not found\"}");
        auto number = suffix.substr(0, slash);
        if (number.empty() || number.find_first_not_of("0123456789") != std::string::npos)
            return reply(400, "{\"error\":\"invalid port\"}");
        int port;
        try { port = std::stoi(number); } catch (...) { return reply(400, "{\"error\":\"invalid port\"}"); }
        if (!topic_http::allowed(port)) return reply(403, "{\"error\":\"port not allowed\"}");
        auto action = suffix.substr(slash + 1);
        const bool read = action == "messages" || action == "subscriptions" || action == "status";
        const bool write = action == "subscribe" || action == "unsubscribe" || action == "publish" ||
                           action == "create-topic" || action == "delete-topic" || action == "clear-messages";
        if ((!read && !write) || (read && req.method() != http::verb::get) ||
            (write && req.method() != http::verb::post)) return reply(405, "{\"error\":\"invalid operation\"}");
        if (write) {
            if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin\"}");
            if (action != "clear-messages") {
                Json::Value body;
                if (!parseJsonBody(req.body(), body) || !body["topic"].isString() ||
                    body["topic"].asString().empty() || body["topic"].asString().size() > 128 ||
                    (action == "publish" && (!body["message"].isString() || body["message"].asString().size() > 1024)))
                    return reply(400, "{\"error\":\"invalid body\"}");
            }
        }
        std::string text;
        if (!topic_http::request(port, "/" + action, write ? (req.body().empty() ? "{}" : req.body()) : "", text))
            return reply(503, "{\"error\":\"client unavailable\"}");
        return reply(200, text);
    }

    // 3. RPC 调用测试（支持 round_robin / random / least_used / adaptive）
    if (path == "/api/rpc/call") {
        if (req.method() != http::verb::post) {
            auto res = reply(405, "{\"error\":\"POST required\"}");
            res.set(http::field::allow, "POST");
            return res;
        }
        if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin or content type\"}");
        Json::Value body;
        if (!parseJsonBody(req.body(), body) ||
            !body["method"].isString() || !body["params"].isObject() || !body["callType"].isString())
            return reply(400, "{\"error\":\"invalid JSON request\"}");
        auto method = body["method"].asString(), type = body["callType"].asString();
        if (method.empty() || method.size() > 128 ||
            (type != "sync" && type != "future" && type != "callback") || json(body["params"]).size() > 2048)
            return reply(400, "{\"error\":\"invalid method, parameters or call type\"}");
        if (!invoker && !multi_invoker) return reply(503, "{\"error\":\"RPC invoker unavailable\"}");
        int count = 1;
        if (body.isMember("count")) {
            if (!body["count"].isInt() || body["count"].asInt() < 1 || body["count"].asInt() > 100)
                return reply(400, "{\"error\":\"count must be 1..100\"}");
            count = body["count"].asInt();
        }
        if (body.isMember("routing") && !body["routing"].isString())
            return reply(400, "{\"error\":\"invalid routing strategy\"}");
        if (body.isMember("clientId") && !body["clientId"].isString())
            return reply(400, "{\"error\":\"invalid clientId\"}");
        const std::string client_id = body.get("clientId", "gateway-console").asString();
        if (!BenchmarkRunner::isKnownConsumer(client_id))
            return reply(400, "{\"error\":\"unknown consumer clientId\"}");
        const std::string routing = body.get("routing", "round_robin").asString();
        client::RoutingStrategy strategy;
        if (!parseRoutingStrategy(routing, strategy))
            return reply(400, "{\"error\":\"invalid routing strategy\"}");

        Json::Value calls(Json::arrayValue), distribution(Json::objectValue);
        int succeeded = 0;
        int invalid_param_count = 0;
        std::string first_error;
        for (int i = 0; i < count; ++i) {
            Address local;
            auto start = std::chrono::steady_clock::now();
            RpcResult outcome = multi_invoker
                ? multi_invoker(client_id, method, body["params"], type, local, strategy)
                : invoker(method, body["params"], type, local, strategy);
            double duration = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            Json::Value result(Json::objectValue);
            result["ok"] = outcome.status == 200;
            result["clientId"] = client_id;
            result["host"] = local.first;
            result["port"] = local.second;
            result["callType"] = type;
            result["routing"] = routing;
            result["duration_ms"] = duration;
            if (outcome.status == 200) { result["result"] = outcome.value; ++succeeded; }
            else {
                result["error"] = outcome.error;
                if (first_error.empty()) first_error = outcome.error;
                if (outcome.status == 400) ++invalid_param_count;
            }
            try { if (store) store->recordCall(method, type, local, outcome.status == 200, duration, outcome.error); }
            catch (const std::exception&) { return reply(503, "{\"error\":\"history storage unavailable\"}"); }
            if (count == 1) return reply(outcome.status, json(result));
            if (!local.first.empty()) {
                auto key = local.first + ":" + std::to_string(local.second);
                distribution[key] = distribution.get(key, 0).asInt() + 1;
            }
            calls.append(result);
        }
        Json::Value summary(Json::objectValue);
        summary["ok"] = succeeded == count;
        summary["clientId"] = client_id;
        summary["routing"] = routing;
        summary["count"] = count;
        summary["succeeded"] = succeeded;
        summary["failed"] = count - succeeded;
        summary["all_invalid_params"] = (succeeded < count && invalid_param_count == (count - succeeded));
        if (succeeded < count) {
            summary["error"] = succeeded > 0
                ? ("批量调用部分失败：成功 " + std::to_string(succeeded) + "/" + std::to_string(count) +
                   " 次，失败 " + std::to_string(count - succeeded) + " 次（示例异常: " + first_error + "）")
                : (!first_error.empty() ? first_error : "批量调用全部失败");
        }
        summary["calls"] = calls;
        summary["distribution"] = distribution;
        return reply(200, json(summary));
    }

    // 4. 高并发压测与选路控制接口
    if (path == "/api/benchmark/start") {
        if (req.method() != http::verb::post) return reply(405, "{\"error\":\"POST required\"}");
        if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin\"}");
        if (!bench) return reply(503, "{\"error\":\"benchmark runner unavailable\"}");
        Json::Value body;
        if (!parseJsonBody(req.body(), body) || !body["method"].isString() || !body["params"].isObject())
            return reply(400, "{\"error\":\"invalid benchmark request\"}");
        const std::string exp_name = body.get("experiment_name", "").asString();
        const std::string method = body["method"].asString();
        const std::string call_type = body.get("callType", "sync").asString();
        const std::string routing = body.get("routing", "adaptive").asString();
        const std::string client_id = body.get("clientId", "bench-runner").asString();
        const std::string mode = body.get("mode", "requests").asString();
        int concurrency = body.get("concurrency", 16).asInt();
        int total_requests = body.get("totalRequests", 2000).asInt();
        int duration_seconds = body.get("durationSeconds", 10).asInt();
        bool reset_before_run = body.get("resetBeforeRun", false).asBool();
        std::string err;
        if (!bench->start(exp_name, method, body["params"], call_type, routing, concurrency,
                          mode, total_requests, duration_seconds, reset_before_run, err, client_id)) {
            Json::Value out(Json::objectValue);
            out["started"] = false;
            out["error"] = err;
            return reply(409, json(out));
        }
        return reply(202, "{\"started\":true}");
    }
    if (path == "/api/benchmark/stop") {
        if (req.method() != http::verb::post) return reply(405, "{\"error\":\"POST required\"}");
        if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin\"}");
        if (!bench) return reply(503, "{\"error\":\"benchmark runner unavailable\"}");
        bench->requestStop();
        return reply(200, "{\"stopping\":true}");
    }
    if (path == "/api/routing/reset") {
        if (req.method() != http::verb::post) return reply(405, "{\"error\":\"POST required\"}");
        if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin\"}");
        if (!bench) return reply(503, "{\"error\":\"benchmark runner unavailable\"}");
        Json::Value body;
        std::string client_id;
        if (!req.body().empty() && parseJsonBody(req.body(), body) && body["clientId"].isString()) {
            client_id = body["clientId"].asString();
        }
        bench->resetRouting(client_id);
        return reply(200, "{\"ok\":true}");
    }

    // 5. 演示节点动态扩缩容控制接口（8083..8090 节点池上下线）
    if (path.rfind("/api/nodes/", 0) == 0) {
        if (req.method() != http::verb::post) return reply(405, "{\"error\":\"POST required\"}");
        if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin\"}");
        if (!nodes) return reply(503, "{\"error\":\"node manager unavailable\"}");
        auto suffix = path.substr(std::string("/api/nodes/").size());
        auto slash = suffix.find('/');
        if (slash == std::string::npos) return reply(404, "{\"error\":\"not found\"}");
        auto num = suffix.substr(0, slash);
        auto action = suffix.substr(slash + 1);
        if (num.empty() || num.find_first_not_of("0123456789") != std::string::npos)
            return reply(400, "{\"error\":\"invalid port\"}");
        int rpc_port = std::stoi(num);
        if (!nodes->isManagedPort(rpc_port)) return reply(403, "{\"error\":\"port not managed\"}");
        std::string err;
        Json::Value out(Json::objectValue);
        out["port"] = rpc_port;
        if (action == "start") {
            int pid = 0;
            if (!nodes->startNode(rpc_port, err, pid)) {
                out["ok"] = false; out["error"] = err;
                return reply(500, json(out));
            }
            out["ok"] = true; out["pid"] = pid;
            return reply(200, json(out));
        } else if (action == "stop") {
            if (!nodes->stopNode(rpc_port, err)) {
                out["ok"] = false; out["error"] = err;
                return reply(409, json(out));
            }
            out["ok"] = true;
            return reply(200, json(out));
        }
        return reply(404, "{\"error\":\"unknown node action\"}");
    }

    // 6. 演示节点故障/延迟注入接口（允许本机 8083..8099 节点）
    if (path.rfind("/api/fault-nodes/", 0) == 0) {
        if (req.method() != http::verb::post) return reply(405, "{\"error\":\"POST required\"}");
        if (!validConsolePost(req)) return reply(403, "{\"error\":\"invalid request origin\"}");
        auto num = path.substr(std::string("/api/fault-nodes/").size());
        if (num.empty() || num.find_first_not_of("0123456789") != std::string::npos)
            return reply(400, "{\"error\":\"invalid port\"}");
        int rpc_port = std::stoi(num);
        if (rpc_port < 8083 || rpc_port > 8099) return reply(403, "{\"error\":\"port not controllable\"}");
        std::string text;
        if (!topic_http::request(rpc_port + 11000, "/fault", req.body(), text))
            return reply(503, "{\"error\":\"node fault injector unavailable\"}");
        return reply(200, text);
    }

    if (req.method() != http::verb::get) {
        auto res = reply(405, "{\"error\":\"GET required\"}");
        res.set(http::field::allow, "GET");
        return res;
    }
    const std::string clean_path = (path.rfind("/?", 0) == 0) ? "/" : path;
    if (clean_path.find('?') != std::string::npos) return reply(400, "{\"error\":\"unexpected query\"}");

    try {
        if (clean_path == "/api/nodes") {
            Json::Value root(Json::objectValue);
            root["nodes"] = nodes ? nodes->listJson(snapshot()) : Json::Value(Json::arrayValue);
            return reply(200, json(root));
        }
        if (clean_path == "/api/consumers") {
            Json::Value root(Json::objectValue);
            root["consumers"] = bench ? bench->consumersJson() : Json::Value(Json::arrayValue);
            return reply(200, json(root));
        }
        if (clean_path == "/api/benchmark/status") {
            if (!bench) return reply(503, "{\"error\":\"benchmark runner unavailable\"}");
            return reply(200, json(bench->status()));
        }
        if (clean_path == "/api/benchmark/history") {
            Json::Value root(Json::objectValue);
            root["records"] = store ? store->benchmarkHistory(50) : Json::Value(Json::arrayValue);
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
        if (clean_path == "/api/routing/feedback") {
            Json::Value root(Json::objectValue);
            root["feedback"] = bench ? bench->feedbackJson(false) : Json::Value(Json::arrayValue);
            return reply(200, json(root));
        }
        if (clean_path == "/api/fault-nodes") {
            std::set<int> candidate_ports;
            for (const auto& [method, hosts] : snapshot()) {
                for (const auto& [ip, port] : hosts) {
                    if (ip == "127.0.0.1" && port >= 8083 && port <= 8099) candidate_ports.insert(port);
                }
            }
            Json::Value rows(Json::arrayValue);
            for (int p : candidate_ports) {
                std::string text;
                if (!topic_http::request(p + 11000, "/fault", "", text)) continue;
                Json::Value info;
                if (parseJsonBody(text, info)) rows.append(info);
            }
            Json::Value root(Json::objectValue);
            root["nodes"] = rows;
            return reply(200, json(root));
        }
        if (clean_path == "/api/overview") {
            Json::Value root(Json::objectValue);
            auto snap = snapshot();
            std::set<std::string> unique_nodes;
            Json::Value providers(Json::arrayValue);
            for (const auto& [method, hosts] : snap) {
                for (const auto& [ip, port] : hosts) {
                    unique_nodes.insert(ip + ":" + std::to_string(port));
                    Json::Value p(Json::objectValue);
                    p["method"] = method; p["host"] = ip; p["port"] = port;
                    providers.append(p);
                }
            }
            root["method_count"] = Json::UInt64(snap.size());
            root["node_count"] = Json::UInt64(unique_nodes.size());
            root["providers"] = providers;
            root["nodes"] = nodes ? nodes->listJson(snap) : Json::Value(Json::arrayValue);
            root["storage"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "memory" : "mysql";

            std::string ts_text;
            if (topic_http::request(topic_http::topicServerPort(), "/status", "", ts_text)) {
                Json::Value ts;
                if (parseJsonBody(ts_text, ts)) {
                    root["topic_server"] = ts;
                }
            } else {
                Json::Value ts(Json::objectValue);
                ts["online"] = false;
                ts["topic_count"] = 0;
                ts["connected_subscribers"] = 0;
                root["topic_server"] = ts;
            }
            Json::Value tclients(Json::arrayValue);
            for (int port : topic_http::ports()) {
                std::string text;
                if (!topic_http::request(port, "/status", "", text)) continue;
                Json::Value status;
                if (parseJsonBody(text, status) && status["connected"].isBool() && status["name"].isString()) {
                    Json::Value item(Json::objectValue);
                    item["port"] = port;
                    item["name"] = status["name"];
                    item["online"] = status["connected"];
                    item["messages"] = status.get("received", 0);
                    tclients.append(item);
                }
            }
            root["topic_clients"] = tclients;
            root["consumers"] = bench ? bench->consumersJson() : Json::Value(Json::arrayValue);
            root["events"] = store ? store->eventHistory(10) : Json::Value(Json::arrayValue);
            root["benchmarks"] = store ? store->benchmarkHistory(5) : Json::Value(Json::arrayValue);
            return reply(200, json(root));
        }

        if (clean_path == "/api/discovery" || clean_path == "/api/methods") {
            Json::Value rows(Json::arrayValue), root(Json::objectValue);
            for (const auto& [method, hosts] : snapshot()) {
                if (clean_path == "/api/methods") {
                    Json::Value item(Json::objectValue);
                    item["method"] = method;
                    item["parameters"] = store ? store->schema(method) : Json::Value();
                    rows.append(item);
                } else for (const auto& [ip, port] : hosts) {
                    Json::Value item(Json::objectValue);
                    item["method"] = method; item["host"] = ip; item["port"] = port; rows.append(item);
                }
            }
            root[clean_path == "/api/methods" ? "methods" : "providers"] = rows;
            return reply(200, json(root));
        }
        if (clean_path == "/api/services") {
            Json::Value rows(Json::arrayValue), root(Json::objectValue);
            if (store) for (const auto& record : store->snapshot()) {
                if (record.method.rfind("__service_bus_", 0) == 0) continue;
                Json::Value item(Json::objectValue);
                item["method"] = record.method; item["host"] = record.host.first;
                item["port"] = record.host.second; item["status"] = record.online ? "online" : "offline";
                rows.append(item);
            }
            root["services"] = rows;
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
        if (path == "/api/rpc/history") {
            Json::Value root(Json::objectValue);
            root["records"] = store ? store->callHistory(50) : Json::Value(Json::arrayValue);
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
        if (path == "/api/health") {
            Json::Value rows(Json::arrayValue), root(Json::objectValue);
            if (health) for (const auto& [method, hosts] : health()) for (const auto& [host, record] : hosts) {
                Json::Value item(Json::objectValue);
                const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - record.first).count();
                item["method"] = method; item["host"] = host.first; item["port"] = host.second;
                item["last_seen_ms"] = Json::Int64(age);
                item["online"] = record.second == 0;
                item["healthy"] = record.second == 0 && age < 90000;
                item["status"] = record.second == 2 ? "offline" : (record.second == 1 || age >= 90000 ? "timeout" : "healthy");
                rows.append(item);
            }
            root["providers"] = rows;
            root["timeout_seconds"] = 90;
            return reply(200, json(root));
        }
        if (path == "/api/events") {
            Json::Value root(Json::objectValue);
            root["events"] = store ? store->eventHistory(50) : Json::Value(Json::arrayValue);
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
        if (path == "/api/topics") {
            std::string text;
            if (topic_http::request(topic_http::topicServerPort(), "/topics", "", text)) {
                Json::Value live;
                if (parseJsonBody(text, live)) {
                    live["server_online"] = true;
                    return reply(200, json(live));
                }
            }
            Json::Value root(Json::objectValue);
            root["topics"] = Json::Value(Json::arrayValue);
            root["server_online"] = false;
            root["connected_subscribers"] = 0;
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
        if (path.rfind("/api/topics/", 0) == 0 && path.find("/messages") != std::string::npos) {
            auto topic_start = std::string("/api/topics/").size();
            auto msg_pos = path.find("/messages");
            std::string topic_name = path.substr(topic_start, msg_pos - topic_start);
            if (topic_name.empty() || topic_name.size() > 128) return reply(400, "{\"error\":\"invalid topic name\"}");
            Json::Value root(Json::objectValue);
            root["topic"] = topic_name;
            Json::Value rows = store ? store->topicMessages(topic_name, 100) : Json::Value(Json::arrayValue);
            if (rows.empty()) {
                std::string ts_text;
                if (topic_http::request(topic_http::topicServerPort(), "/messages", "", ts_text)) {
                    Json::Value live;
                    if (parseJsonBody(ts_text, live) && live["messages"].isArray()) {
                        for (const auto& m : live["messages"]) {
                            if (m["topic"].asString() == topic_name) rows.append(m);
                        }
                    }
                }
            }
            root["messages"] = rows;
            return reply(200, json(root));
        }
        if (path == "/api/topic-events") {
            std::string text;
            if (topic_http::request(topic_http::topicServerPort(), "/events", "", text)) {
                Json::Value live;
                if (parseJsonBody(text, live)) return reply(200, json(live));
            }
            Json::Value root(Json::objectValue);
            root["events"] = store ? store->topicEvents(100) : Json::Value(Json::arrayValue);
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
    } catch (const std::exception&) {
        return reply(503, "{\"error\":\"storage_unavailable\"}");
    }

    std::string filename, type;
    if (clean_path == "/" || clean_path == "/index.html") { filename = "index.html"; type = "text/html; charset=utf-8"; }
    else if (clean_path.rfind("/assets/", 0) == 0) {
        auto name = clean_path.substr(8);
        if (name.empty() || name == "." || name == ".." || name.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos)
            return reply(404, "Not Found", "text/plain");
        if (name.size() >= 3 && name.substr(name.size() - 3) == ".js") type = "application/javascript";
        else if (name.size() >= 4 && name.substr(name.size() - 4) == ".css") type = "text/css";
        else if (name.size() >= 6 && name.substr(name.size() - 6) == ".woff2") type = "font/woff2";
        else if (name.size() >= 5 && name.substr(name.size() - 5) == ".woff") type = "font/woff";
        else if (name.size() >= 4 && name.substr(name.size() - 4) == ".svg") type = "image/svg+xml";
        else return reply(404, "Not Found", "text/plain");
        filename = "assets/" + name;
    } else return reply(404, "Not Found", "text/plain");

    std::ifstream file(dist + "/" + filename, std::ios::binary | std::ios::ate);
    if (!file) return reply(503, "Frontend assets unavailable", "text/plain");
    if (file.tellg() < 0 || file.tellg() > 16 * 1024 * 1024) return reply(503, "Asset too large", "text/plain");
    std::string content(static_cast<size_t>(file.tellg()), '\0');
    file.seekg(0);
    file.read(content.data(), content.size());
    if (!file) return reply(503, "Failed to read asset", "text/plain");
    return reply(200, std::move(content), type);
}

inline void serve(int port, const std::shared_ptr<database::ServiceStore>& store,
                  Snapshot snapshot, const std::string& dist,
                  HealthSnapshot health = {}, RpcInvoker invoker = {},
                  BenchmarkRunner* bench = nullptr, NodeManager* nodes = nullptr,
                  MultiRpcInvoker multi_invoker = {}) {
    using namespace boost::asio;
    io_context ioc;
    ip::tcp::acceptor acceptor(ioc, {ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)});
    for (;;) {
        ip::tcp::socket socket(ioc);
        acceptor.accept(socket);
        std::thread([socket = std::move(socket), store, snapshot, dist, health, invoker, bench, nodes, multi_invoker]() mutable {
            try {
                beast::tcp_stream stream(std::move(socket));
                stream.expires_after(std::chrono::seconds(10));
                beast::flat_buffer buffer;
                http::request_parser<http::string_body> parser;
                parser.body_limit(8192);
                http::read(stream, buffer, parser);
                auto response = handle(parser.get(), store, snapshot, dist, health, invoker, bench, nodes, multi_invoker);
                response.keep_alive(false);
                http::write(stream, response);
            } catch (const std::exception&) {}
        }).detach();
    }
}
} // namespace myrpc::dashboard
