#pragma once
// 仅代理本机白名单控制端口，默认 19001–19003；如改客户端端口，启动注册中心前设置
// SERVICE_BUS_TOPIC_CLIENT_PORTS。这里是端口探测，不是客户端主动注册；见 GRADUATION_DEFENSE_GUIDE.md。
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <jsoncpp/json/json.h>
#include <chrono>
#include <cstdlib>
#include <sstream>
#include <set>

namespace myrpc::dashboard {
namespace topic_http {
namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

inline std::set<int> ports() {
    std::set<int> result;
    const char* setting = std::getenv("SERVICE_BUS_TOPIC_CLIENT_PORTS");
    std::istringstream input(setting ? setting : "19001,19002,19003,19004,19005");
    std::string part;
    while (std::getline(input, part, ',') && result.size() < 64) {
        try {
            size_t pos = 0;
            int port = std::stoi(part, &pos);
            if (pos == part.size() && port > 0 && port < 65536) result.insert(port);
        } catch (...) {}
    }
    return result;
}
inline int topicServerPort() {
    const char* setting = std::getenv("SERVICE_BUS_TOPIC_SERVER_HTTP_PORT");
    if (!setting) return 18087;
    try {
        int port = std::stoi(setting);
        return (port > 0 && port < 65536) ? port : 18087;
    } catch (...) { return 18087; }
}
inline bool allowed(int port) { return ports().count(port) != 0; }
inline bool request(int port, const std::string& path, const std::string& body,
                    std::string& response) {
    try {
        boost::asio::io_context ioc;
        beast::tcp_stream stream(ioc);
        stream.expires_after(std::chrono::milliseconds(700));
        stream.connect({boost::asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)});
        http::request<http::string_body> req{body.empty() ? http::verb::get : http::verb::post, path, 11};
        req.set(http::field::host, "127.0.0.1");
        if (!body.empty()) {
            req.set(http::field::content_type, "application/json");
            req.set("X-Service-Bus-Console", "1");
            req.body() = body;
            req.prepare_payload();
        }
        http::write(stream, req);
        beast::flat_buffer buffer;
        http::response_parser<http::string_body> parser;
        parser.body_limit(65536);
        http::read(stream, buffer, parser);
        if (parser.get().result() != http::status::ok) return false;
        response = parser.get().body();
        return true;
    } catch (...) { return false; }
}
} // namespace topic_http
} // namespace myrpc::dashboard
