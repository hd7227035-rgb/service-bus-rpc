#pragma once
// 控制台同源 HTTP API 与静态文件入口；主题客户端端口探测/代理位于 topic_http.hpp。
// 注意主题列表/事件来自本注册中心的 store，与 topic_server 的 store 分属不同进程；详见 CONSOLE_HANDOFF.md。
#include "source/client/rpc_client.hpp"
#include "source/database/service_store.hpp"
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <map>
#include <set>
#include <thread>
#include "topic_http.hpp"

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


using Snapshot = std::function<std::map<std::string, std::set<Address>>() >;
using HealthRecord = std::pair<std::chrono::steady_clock::time_point, int>;
using HealthSnapshot = std::function<std::map<std::string, std::map<Address, HealthRecord>>() >;
using RpcInvoker = std::function<RpcResult(const std::string&, const Json::Value&, const std::string&,
                                           Address&, client::RoutingStrategy)>;
inline std::string json(const Json::Value& value) {
    Json::StreamWriterBuilder writer; writer["indentation"] = "";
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
inline Response handle(const Request& req, const std::shared_ptr<database::ServiceStore>& store,
                       const Snapshot& snapshot, const std::string& dist,
                       const HealthSnapshot& health = {}, const RpcInvoker& invoker = {}) {
    const std::string path(req.target());
    if (path == "/api/topic-clients" && req.method() == http::verb::get) {
        Json::Value rows(Json::arrayValue), root(Json::objectValue);
        for (int port : topic_http::ports()) {
            std::string text;
            if (!topic_http::request(port, "/status", "", text)) continue;
            Json::Value status;
            Json::CharReaderBuilder reader;
            std::istringstream input(text);
            std::string errors;
            if (!Json::parseFromStream(reader, input, &status, &errors) || !status.isObject() ||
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
                           action == "create-topic" || action == "delete-topic";
        if ((!read && !write) || (read && req.method() != http::verb::get) ||
            (write && req.method() != http::verb::post)) return reply(405, "{\"error\":\"invalid operation\"}");
        if (write) {
            const std::string origin(req[http::field::origin]), host(req[http::field::host]);
            if (req[http::field::content_type] != "application/json" || req["X-Service-Bus-Console"] != "1" ||
                (origin.size() && origin != "http://" + host) ||
                (req[http::field::sec_fetch_site] != "" && req[http::field::sec_fetch_site] != "same-origin") ||
                req.body().size() > 4096 || (host.size() && host.rfind("127.0.0.1:", 0) != 0 && host.rfind("localhost:", 0) != 0))
                return reply(403, "{\"error\":\"invalid request origin\"}");
            Json::Value body; Json::CharReaderBuilder reader; std::string errors;
            std::istringstream input(req.body());
            if (!Json::parseFromStream(reader, input, &body, &errors) || !body.isObject() || !body["topic"].isString() ||
                body["topic"].asString().empty() || body["topic"].asString().size() > 128 ||
                (action == "publish" && (!body["message"].isString() || body["message"].asString().size() > 1024)))
                return reply(400, "{\"error\":\"invalid body\"}");
        }
        std::string text;
        if (!topic_http::request(port, "/" + action, write ? req.body() : "", text))
            return reply(503, "{\"error\":\"client unavailable\"}");
        return reply(200, text);
    }
    if (path == "/api/rpc/call") {
        if (req.method() != http::verb::post) {
            auto res = reply(405, "{\"error\":\"POST required\"}");
            res.set(http::field::allow, "POST"); return res;
        }
        const std::string origin(req[http::field::origin]);
        const std::string host(req[http::field::host]);
        if (req[http::field::content_type] != "application/json" || req["X-Service-Bus-Console"] != "1" ||
            (origin.size() && origin != "http://" + host) || req.body().size() > 4096 ||
            (host.size() && host.rfind("127.0.0.1:", 0) != 0 && host.rfind("localhost:", 0) != 0) ||
            (req[http::field::sec_fetch_site] != "" && req[http::field::sec_fetch_site] != "same-origin"))
            return reply(403, "{\"error\":\"invalid request origin or content type\"}");
        Json::Value body;
        Json::CharReaderBuilder reader;
        std::string errors;
        std::istringstream input(req.body());
        if (!Json::parseFromStream(reader, input, &body, &errors) || !body.isObject() ||
            !body["method"].isString() || !body["params"].isObject() || !body["callType"].isString())
            return reply(400, "{\"error\":\"invalid JSON request\"}");
        auto method = body["method"].asString(), type = body["callType"].asString();
        if (method.empty() || method.size() > 128 ||
            (type != "sync" && type != "future" && type != "callback") || json(body["params"]).size() > 2048)
            return reply(400, "{\"error\":\"invalid method, parameters or call type\"}");
        if (!invoker) return reply(503, "{\"error\":\"RPC invoker unavailable\"}");
        int count = 1;
        if (body.isMember("count")) {
            if (!body["count"].isInt() || body["count"].asInt() < 1 || body["count"].asInt() > 100)
                return reply(400, "{\"error\":\"count must be 1..100\"}");
            count = body["count"].asInt();
        }
        if (body.isMember("routing") && !body["routing"].isString())
            return reply(400, "{\"error\":\"invalid routing strategy\"}");
        const std::string routing = body.get("routing", "round_robin").asString();
        client::RoutingStrategy strategy;
        if (routing == "round_robin") strategy = client::RoutingStrategy::RoundRobin;
        else if (routing == "random") strategy = client::RoutingStrategy::Random;
        else if (routing == "least_used") strategy = client::RoutingStrategy::LeastUsed;
        else return reply(400, "{\"error\":\"invalid routing strategy\"}");
        Json::Value calls(Json::arrayValue), distribution(Json::objectValue);
        int succeeded = 0;
        for (int i = 0; i < count; ++i) {
            Address local;
            auto start = std::chrono::steady_clock::now();
            RpcResult outcome = invoker(method, body["params"], type, local, strategy);
            double duration = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            Json::Value result(Json::objectValue);
            result["ok"] = outcome.status == 200;
            result["host"] = local.first;
            result["port"] = local.second;
            result["callType"] = type;
            result["duration_ms"] = duration;
            if (outcome.status == 200) { result["result"] = outcome.value; ++succeeded; }
            else result["error"] = outcome.error;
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
        summary["count"] = count;
        summary["succeeded"] = succeeded;
        summary["calls"] = calls;
        summary["distribution"] = distribution;
        return reply(200, json(summary));
    }
    if (req.method() != http::verb::get) {
        auto res = reply(405, "{\"error\":\"GET required\"}"); res.set(http::field::allow, "GET"); return res;
    }
    if (path.find('?') != std::string::npos) return reply(400, "{\"error\":\"unexpected query\"}");
    try {
        if (path == "/api/discovery" || path == "/api/methods") {
            Json::Value rows(Json::arrayValue), root(Json::objectValue);
            for (const auto& [method, hosts] : snapshot()) {
                if (path == "/api/methods") {
                    Json::Value item(Json::objectValue);
                    item["method"] = method;
                    item["parameters"] = store ? store->schema(method) : Json::Value();
                    rows.append(item);
                } else for (const auto& [ip, port] : hosts) {
                    Json::Value item(Json::objectValue);
                    item["method"] = method; item["host"] = ip; item["port"] = port; rows.append(item);
                }
            }
            root[path == "/api/methods" ? "methods" : "providers"] = rows;
            return reply(200, json(root));
        }
        if (path == "/api/services") {
            Json::Value rows(Json::arrayValue), root(Json::objectValue);
            if (store) for (const auto& record : store->snapshot()) {
                Json::Value item(Json::objectValue);
                item["method"] = record.method; item["host"] = record.host.first;
                item["port"] = record.host.second; item["status"] = record.online ? "online" : "offline";
                rows.append(item);
            }
            root["services"] = rows; root["source"] =
                dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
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
            root["providers"] = rows; root["timeout_seconds"] = 90;
            return reply(200, json(root));
        }
        if (path == "/api/events") {
            Json::Value root(Json::objectValue);
            root["events"] = store ? store->eventHistory(50) : Json::Value(Json::arrayValue);
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
        if (path == "/api/topics") {
            Json::Value root(Json::objectValue);
            root["topics"] = store ? store->topicSnapshot() : Json::Value(Json::arrayValue);
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
        if (path.rfind("/api/topics/", 0) == 0 && path.find("/messages") != std::string::npos) {
            auto topic_start = std::string("/api/topics/").size();
            auto msg_pos = path.find("/messages");
            if (msg_pos == std::string::npos) return reply(400, "{\"error\":\"invalid path\"}");
            std::string topic_name = path.substr(topic_start, msg_pos - topic_start);
            if (topic_name.empty() || topic_name.size() > 128) return reply(400, "{\"error\":\"invalid topic name\"}");
            Json::Value root(Json::objectValue);
            root["topic"] = topic_name;
            root["messages"] = store ? store->topicMessages(topic_name, 100) : Json::Value(Json::arrayValue);
            return reply(200, json(root));
        }
        if (path == "/api/topic-events") {
            Json::Value root(Json::objectValue);
            root["events"] = store ? store->topicEvents(100) : Json::Value(Json::arrayValue);
            root["source"] = dynamic_cast<database::MemoryServiceStore*>(store.get()) ? "not_configured" : "service_store";
            return reply(200, json(root));
        }
    } catch (const std::exception&) { return reply(503, "{\"error\":\"storage_unavailable\"}"); }
    std::string filename, type;
    if (path == "/" || path == "/index.html") { filename = "index.html"; type = "text/html; charset=utf-8"; }
    else if (path.rfind("/assets/", 0) == 0) {
        auto name = path.substr(8);
        if (name.empty() || name == "." || name == ".." || name.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos)
            return reply(404, "Not Found", "text/plain");
        if (name.size() >= 3 && name.substr(name.size()-3) == ".js") type = "application/javascript";
        else if (name.size() >= 4 && name.substr(name.size()-4) == ".css") type = "text/css";
        else return reply(404, "Not Found", "text/plain");
        filename = "assets/" + name;
    } else return reply(404, "Not Found", "text/plain");
    std::ifstream file(dist + "/" + filename, std::ios::binary | std::ios::ate);
    if (!file) return reply(503, "Frontend assets unavailable", "text/plain");
    if (file.tellg() < 0 || file.tellg() > 2 * 1024 * 1024) return reply(503, "Asset too large", "text/plain");
    std::string content(static_cast<size_t>(file.tellg()), '\0');
    file.seekg(0); file.read(content.data(), content.size());
    if (!file) return reply(503, "Failed to read asset", "text/plain");
    return reply(200, std::move(content), type);
}
inline void serve(int port, const std::shared_ptr<database::ServiceStore>& store,
                  Snapshot snapshot, const std::string& dist,
                  HealthSnapshot health = {}, RpcInvoker invoker = {}) {
    using namespace boost::asio;
    io_context ioc;
    ip::tcp::acceptor acceptor(ioc, {ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)});
    for (;;) {
        ip::tcp::socket socket(ioc);
        acceptor.accept(socket);
        std::thread([socket = std::move(socket), store, snapshot, dist, health, invoker]() mutable {
            try {
                beast::tcp_stream stream(std::move(socket));
                stream.expires_after(std::chrono::seconds(5));
                beast::flat_buffer buffer;
                http::request_parser<http::string_body> parser;
                parser.body_limit(4096);
                http::read(stream, buffer, parser);
                auto response = handle(parser.get(), store, snapshot, dist, health, invoker);
                response.keep_alive(false);
                http::write(stream, response);
            } catch (const std::exception&) {}
        }).detach();
    }
}
} // namespace myrpc::dashboard
