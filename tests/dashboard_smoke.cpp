#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include "examples/beast_dashboard.hpp"
#include <cassert>
#include <chrono>
#include <iostream>

int main() {
    using namespace myrpc::dashboard;
    auto store = std::make_shared<myrpc::database::MemoryServiceStore>();
    Json::Value schema(Json::arrayValue), field(Json::objectValue);
    field["name"] = "a"; field["type"] = "integer"; schema.append(field);
    assert(store->registerSchema("add", schema));
    assert(store->schema("add") == schema);
    Json::Value different(Json::arrayValue);
    assert(!store->registerSchema("add", different));
    Snapshot empty = [] { return std::map<std::string, std::set<myrpc::Address>>{}; };
    Request get{http::verb::get, "/api/rpc/call", 11};
    assert(handle(get, store, empty, "").result_int() == 405);
    Request post{http::verb::post, "/api/rpc/call", 11};
    post.set(http::field::content_type, "application/json");
    post.set("X-Service-Bus-Console", "1");
    post.body() = R"({"method":"add","params":{"a":2},"callType":"sync"})";
    assert(handle(post, store, empty, "").result_int() == 404);
    post.body() = "bad";
    assert(handle(post, store, empty, "").result_int() == 400);
    post.body() = R"({"method":"add","params":{},"callType":"callback"})";
    assert(handle(post, store, empty, "").result_int() == 404);
    post.erase("X-Service-Bus-Console");
    assert(handle(post, store, empty, "").result_int() == 403);
    Request methods{http::verb::get, "/api/methods", 11};
    Snapshot live = [] { return std::map<std::string, std::set<myrpc::Address>>{{"add", {{"127.0.0.1", 8083}}}}; };
    assert(handle(methods, store, live, "").body().find("integer") != std::string::npos);
    Request events{http::verb::get, "/api/events", 11};
    assert(handle(events, store, live, "").body().find("events") != std::string::npos);
    HealthSnapshot health = [] {
        return std::map<std::string, std::map<myrpc::Address, long long>>{
            {"add", {{{"127.0.0.1", 8083}, 120}}}};
    };
    Request healthRequest{http::verb::get, "/api/health", 11};
    assert(handle(healthRequest, store, live, "", health).body().find("last_seen_ms") != std::string::npos);

    // 三种适配路径均需在连接失败时完成，不能把错误响应悬挂在 Future/回调中。
    myrpc::Address missing{"127.0.0.1", 1};
    Json::Value args(Json::objectValue);
    assert(invokeLocal(missing, "add", args).status != 200);
    auto future = invokeFuture(missing, "add", args);
    assert(future.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
    assert(future.get().status != 200);
    std::promise<RpcResult> done;
    auto callback = done.get_future();
    invokeCallback(missing, "add", args, [&done](RpcResult result) { done.set_value(result); });
    assert(callback.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
    assert(callback.get().status != 200);
    std::cout << "dashboard smoke passed\n";
}
