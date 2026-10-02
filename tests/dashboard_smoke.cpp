#include "examples/dashboard_call_api.hpp"
#include <muduo/net/Buffer.h>
#include <cassert>
#include <cstring>
#include <iostream>

int main() {
    using namespace myrpc::dashboard;
    std::string value;
    assert(decode("%7B%22a%22%3A2%7D", value) && value == "{\"a\":2}");
    assert(!decode("%GG", value));
    assert(!decode("%00", value));
    assert(!decode("%", value));
    assert(!decode(std::string(4097, 'x'), value));
    auto makeRequest = [](const std::string& query, bool header) {
        muduo::net::HttpRequest req;
        const char path[] = "/api/rpc/call";
        req.setPath(path, path + sizeof(path) - 1);
        req.setQuery(query.data(), query.data() + query.size());
        if (header) {
            const char field[] = "X-Service-Bus-Console: 1";
            req.addHeader(field, std::strchr(field, ':'), field + sizeof(field) - 1);
        }
        return req;
    };
    std::map<std::string, std::set<myrpc::Address>> none;
    auto request = makeRequest("?method=add&params=%7B%22a%22%3A2%7D", true);
    muduo::net::HttpResponse response(false);
    callRpc(request, &response, none); // 空快照不建立套接字
    auto malformed = makeRequest("?method=add&params=%GG", true);
    muduo::net::HttpResponse invalid(false);
    callRpc(malformed, &invalid, none);
    auto forbidden = makeRequest("?method=add&params=%7B%7D", false);
    muduo::net::HttpResponse rejected(false);
    callRpc(forbidden, &rejected, none);
    auto check = [](muduo::net::HttpResponse& resp, int status, const std::string& error) {
        muduo::net::Buffer buffer;
        resp.appendToBuffer(&buffer);
        const std::string text = buffer.retrieveAllAsString();
        assert(text.find("HTTP/1.1 " + std::to_string(status)) != std::string::npos);
        assert(text.find(error) != std::string::npos);
    };
    check(response, 404, "ok");
    check(invalid, 400, "ok");
    check(rejected, 403, "ok");
    std::cout << "dashboard parser smoke passed\n";
}
