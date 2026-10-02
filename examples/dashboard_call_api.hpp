#pragma once
#include "dashboard_rpc.hpp"
#include <muduo/net/http/HttpRequest.h>
#include <muduo/net/http/HttpResponse.h>
#include <jsoncpp/json/json.h>
#include <chrono>
#include <algorithm>
#include <map>
#include <set>

namespace myrpc::dashboard {
inline bool decode(const std::string& input, std::string& output) {
    output.clear();
    if (input.size() > 4096) return false;
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] != '%') { output.push_back(input[i] == '+' ? ' ' : input[i]); continue; }
        if (i + 2 >= input.size()) return false;
        auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        int hi = hex(input[++i]), lo = hex(input[++i]);
        if (hi < 0 || lo < 0) return false;
        char c = static_cast<char>(hi * 16 + lo);
        if (!c) return false;
        output.push_back(c);
    }
    return true;
}
inline void callRpc(const muduo::net::HttpRequest& req, muduo::net::HttpResponse* resp,
                    const std::map<std::string, std::set<Address>>& providers) {
    auto started = std::chrono::steady_clock::now();
    RpcResult outcome{400, "无效的调用参数", {}};
    // 自定义请求头使普通跨站链接/表单无法发起调用；这不是身份认证。
    if (req.getHeader("X-Service-Bus-Console") != "1") {
        outcome = {403, "仅接受监控台发起的请求", {}};
    } else {
        std::string method, params;
        // Muduo HttpContext 的 query() 保留了前导 '?'。
        const std::string query = !req.query().empty() && req.query()[0] == '?'
            ? req.query().substr(1) : req.query();
        if (query.size() <= 4096) {
            std::map<std::string, std::string> fields;
            size_t pos = 0;
            while (pos < query.size()) {
                auto end = query.find('&', pos);
                if (end == std::string::npos) end = query.size();
                auto eq = query.find('=', pos);
                if (eq >= end || fields.size() >= 2) { fields.clear(); break; }
                std::string key, value;
                if (!decode(query.substr(pos, eq - pos), key) ||
                    !decode(query.substr(eq + 1, end - eq - 1), value) ||
                    !fields.emplace(key, value).second) { fields.clear(); break; }
                pos = end + 1;
            }
            if (fields.size() == 2 && fields.count("method") && fields.count("params")) {
                method = fields["method"];
                params = fields["params"];
                Json::Value args;
                Json::CharReaderBuilder reader;
                std::string errors;
                auto parser = std::unique_ptr<Json::CharReader>(reader.newCharReader());
                if (!method.empty() && method.size() <= 128 && params.size() <= 2048 &&
                    parser->parse(params.data(), params.data() + params.size(), &args, &errors) && args.isObject()) {
                    auto found = providers.find(method);
                    if (found == providers.end() || found->second.empty())
                        outcome = {404, "当前没有可发现的服务节点", {}};
                    else {
                        const auto local = std::find_if(found->second.begin(), found->second.end(),
                                                        [](const Address& host) { return host.first == "127.0.0.1"; });
                        outcome = local == found->second.end()
                            ? RpcResult{400, "当前仅支持本机节点调用", {}}
                            : invokeLocal(*local, method, args);
                    }
                }
            }
        }
    }
    Json::Value result(Json::objectValue);
    result["ok"] = outcome.status == 200;
    if (outcome.status == 200) result["result"] = outcome.value;
    else result["error"] = outcome.error;
    result["duration_ms"] = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(outcome.status));
    resp->setStatusMessage(outcome.status == 200 ? "OK" : "RPC Error");
    resp->setContentType("application/json; charset=utf-8");
    resp->setBody(Json::writeString(writer, result));
}
} // namespace myrpc::dashboard
