#pragma once
#include "source/database/service_store.hpp"
#include "dashboard_call_api.hpp"
#include <muduo/net/http/HttpRequest.h>
#include <muduo/net/http/HttpResponse.h>
#include <jsoncpp/json/json.h>
#include <functional>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace myrpc::dashboard {
inline void serveFrontend(const std::string& path, const std::string& dist,
                          muduo::net::HttpResponse* resp) {
    std::string file;
    std::string type;
    if (path == "/" || path == "/index.html") {
        file = "index.html";
        type = "text/html; charset=utf-8";
    } else if (path.rfind("/assets/", 0) == 0) {
        const std::string name = path.substr(8);
        if (name.empty() || name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos ||
            name == "." || name == "..") {
            resp->setStatusCode(muduo::net::HttpResponse::k404NotFound);
            resp->setStatusMessage("Not Found");
            resp->setBody("Not Found\n");
            return;
        }
        if (name.size() > 3 && name.compare(name.size() - 3, 3, ".js") == 0)
            type = "application/javascript; charset=utf-8";
        else if (name.size() > 4 && name.compare(name.size() - 4, 4, ".css") == 0)
            type = "text/css; charset=utf-8";
        else {
            resp->setStatusCode(muduo::net::HttpResponse::k404NotFound);
            resp->setStatusMessage("Not Found");
            resp->setBody("Not Found\n");
            return;
        }
        file = "assets/" + name;
    } else {
        resp->setStatusCode(muduo::net::HttpResponse::k404NotFound);
        resp->setStatusMessage("Not Found");
        resp->setBody("Not Found\n");
        return;
    }
    std::ifstream input(dist + "/" + file, std::ios::binary | std::ios::ate);
    if (!input) {
        if (file != "index.html") {
            resp->setStatusCode(muduo::net::HttpResponse::k404NotFound);
            resp->setStatusMessage("Not Found");
            resp->setBody("Not Found\n");
        } else {
            resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(503));
            resp->setStatusMessage("Service Unavailable");
            resp->setBody("Frontend assets unavailable; run npm ci && npm run build in frontend/\n");
        }
        return;
    }
    if (input.tellg() < 0 || input.tellg() > 2 * 1024 * 1024) {
        resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(503));
        resp->setStatusMessage("Service Unavailable");
        resp->setBody("Frontend asset cannot be read\n");
        return;
    }
    const auto size = static_cast<std::size_t>(input.tellg());
    std::string body(size, '\0');
    input.seekg(0);
    if (!input.read(body.data(), size)) {
        resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(503));
        resp->setStatusMessage("Service Unavailable");
        resp->setBody("Failed to read frontend assets\n");
        return;
    }
    resp->setStatusCode(muduo::net::HttpResponse::k200Ok);
    resp->setStatusMessage("OK");
    resp->setContentType(type);
    resp->setBody(body);
}

inline void respond(const muduo::net::HttpRequest& req, muduo::net::HttpResponse* resp,
                    const std::shared_ptr<database::ServiceStore>& store,
                    const std::function<std::map<std::string, std::set<Address>>()>& liveSnapshot,
                    const std::string& frontendDist) {
    resp->addHeader("Cache-Control", "no-store");
    resp->addHeader("Referrer-Policy", "no-referrer");
    resp->addHeader("X-Content-Type-Options", "nosniff");
    if (req.method() != muduo::net::HttpRequest::kGet) {
        resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(405));
        resp->setStatusMessage("Method Not Allowed");
        resp->addHeader("Allow", "GET");
        resp->setBody("Method Not Allowed\n");
        return;
    }
    if (req.path() == "/api/rpc/call") {
        callRpc(req, resp, liveSnapshot());
        return;
    }
    if (req.path() == "/api/services") {
        try {
            Json::Value root(Json::objectValue), rows(Json::arrayValue);
            // 空存储代表注册中心的纯内存模式；不把历史记录冒充为实时指标。
            if (store) for (const auto& record : store->snapshot()) {
                Json::Value row(Json::objectValue);
                row["method"] = record.method;
                row["host"] = record.host.first;
                row["port"] = record.host.second;
                row["status"] = record.online ? "online" : "offline";
                rows.append(row);
            }
            root["services"] = rows;
            root["source"] = store ? "service_store" : "not_configured";
            Json::StreamWriterBuilder writer;
            writer["indentation"] = "";
            resp->setStatusCode(muduo::net::HttpResponse::k200Ok);
            resp->setStatusMessage("OK");
            resp->setContentType("application/json; charset=utf-8");
            resp->setBody(Json::writeString(writer, root));
        } catch (const std::exception&) {
            resp->setStatusCode(static_cast<muduo::net::HttpResponse::HttpStatusCode>(503));
            resp->setStatusMessage("Service Unavailable");
            resp->setContentType("application/json; charset=utf-8");
            resp->setBody("{\"error\":\"storage_unavailable\"}");
        }
        return;
    }
    if (req.path() == "/api/discovery") {
        Json::Value root(Json::objectValue), rows(Json::arrayValue);
        for (const auto& [method, hosts] : liveSnapshot()) {
            for (const auto& [ip, port] : hosts) {
                Json::Value row(Json::objectValue);
                row["method"] = method;
                row["host"] = ip;
                row["port"] = port;
                rows.append(row);
            }
        }
        root["providers"] = rows;
        Json::StreamWriterBuilder writer;
        writer["indentation"] = "";
        resp->setStatusCode(muduo::net::HttpResponse::k200Ok);
        resp->setStatusMessage("OK");
        resp->setContentType("application/json; charset=utf-8");
        resp->setBody(Json::writeString(writer, root));
        return;
    }

    serveFrontend(req.path(), frontendDist, resp);
}
} // namespace myrpc::dashboard
