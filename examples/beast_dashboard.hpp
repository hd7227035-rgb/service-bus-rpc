#pragma once
#include "dashboard_rpc.hpp"
#include "source/database/service_store.hpp"
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <map>
#include <set>
#include <thread>

namespace myrpc::dashboard {
namespace beast = boost::beast;
namespace http = beast::http;
using Request = http::request<http::string_body>;
using Response = http::response<http::string_body>;
using Snapshot = std::function<std::map<std::string, std::set<Address>>() >;
using HealthSnapshot = std::function<std::map<std::string, std::map<Address, long long>>() >;

inline std::mutex route_mutex;
inline std::map<std::string, size_t> route_index;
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
                       const HealthSnapshot& health = {}) {
    const std::string path(req.target());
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
        auto live = snapshot();
        auto found = live.find(method);
        if (found == live.end()) return reply(404, "{\"error\":\"service offline\"}");
        auto hosts = std::vector<Address>(found->second.begin(), found->second.end());
        if (hosts.empty()) return reply(404, "{\"error\":\"service offline\"}");
        Address local;
        {
            std::lock_guard<std::mutex> lock(route_mutex);
            auto& index = route_index[method];
            local = hosts[index++ % hosts.size()];
        }
        if (local.first != "127.0.0.1") return reply(400, "{\"error\":\"local provider required\"}");
        auto start = std::chrono::steady_clock::now();
        RpcResult outcome;
        if (type == "sync") outcome = invokeLocal(local, method, body["params"]);
        else if (type == "future") outcome = invokeFuture(local, method, body["params"]).get();
        else {
            auto completion = std::make_shared<std::promise<RpcResult>>();
            auto future = completion->get_future();
            invokeCallback(local, method, body["params"], [completion](RpcResult result) {
                completion->set_value(std::move(result));
            });
            outcome = future.get();
        }
        double duration = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        Json::Value result(Json::objectValue);
        result["ok"] = outcome.status == 200;
        result["host"] = local.first;
        result["port"] = local.second;
        result["callType"] = type;
        result["duration_ms"] = duration;

        if (outcome.status == 200) result["result"] = outcome.value;
        else result["error"] = outcome.error;
        try { if (store) store->recordCall(method, type, local, outcome.status == 200, duration, outcome.error); }
        catch (const std::exception&) { return reply(503, "{\"error\":\"history storage unavailable\"}"); }
        return reply(outcome.status, json(result));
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
            if (health) for (const auto& [method, hosts] : health()) for (const auto& [host, age] : hosts) {
                Json::Value item(Json::objectValue);
                item["method"] = method; item["host"] = host.first; item["port"] = host.second;
                item["last_seen_ms"] = Json::Int64(age); item["healthy"] = age < 90000;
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
                  Snapshot snapshot, const std::string& dist, HealthSnapshot health = {}) {
    using namespace boost::asio;
    io_context ioc;
    ip::tcp::acceptor acceptor(ioc, {ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)});
    for (;;) {
        ip::tcp::socket socket(ioc);
        acceptor.accept(socket);
        std::thread([socket = std::move(socket), store, snapshot, dist, health]() mutable {
            try {
                beast::tcp_stream stream(std::move(socket));
                stream.expires_after(std::chrono::seconds(5));
                beast::flat_buffer buffer;
                http::request_parser<http::string_body> parser;
                parser.body_limit(4096);
                http::read(stream, buffer, parser);
                auto response = handle(parser.get(), store, snapshot, dist, health);
                response.keep_alive(false);
                http::write(stream, response);
            } catch (const std::exception&) {}
        }).detach();
    }
}
} // namespace myrpc::dashboard
