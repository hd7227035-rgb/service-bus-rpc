#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include "examples/beast_dashboard.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>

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
    assert(handle(post, store, empty, "").result_int() == 503);
    post.body() = "bad";
    assert(handle(post, store, empty, "").result_int() == 400);
    post.body() = R"({"method":"add","params":{},"callType":"callback"})";
    assert(handle(post, store, empty, "").result_int() == 503);
    post.erase("X-Service-Bus-Console");
    assert(handle(post, store, empty, "").result_int() == 403);
    Request methods{http::verb::get, "/api/methods", 11};
    Snapshot live = [] { return std::map<std::string, std::set<myrpc::Address>>{{"add", {{"127.0.0.1", 8083}}}}; };
    assert(handle(methods, store, live, "").body().find("integer") != std::string::npos);
    Request events{http::verb::get, "/api/events", 11};
    assert(handle(events, store, live, "").body().find("events") != std::string::npos);
    HealthSnapshot health = [] {
        std::map<std::string, std::map<myrpc::Address, HealthRecord>> result;
        result["add"][myrpc::Address{"127.0.0.1", 8083}] = HealthRecord(
            std::chrono::steady_clock::now() - std::chrono::milliseconds(120), 0);
        return result;
    };
    Request healthRequest{http::verb::get, "/api/health", 11};
    assert(handle(healthRequest, store, live, "", health).body().find("last_seen_ms") != std::string::npos);

    // 未注入原有 RpcClient 时，HTTP 适配层应明确返回不可用，而不是自行创建另一套 RPC 客户端。
    Request unavailable{http::verb::post, "/api/rpc/call", 11};
    unavailable.set(http::field::content_type, "application/json");
    unavailable.set("X-Service-Bus-Console", "1");
    unavailable.body() = R"({"method":"add","params":{},"callType":"sync"})";
    assert(handle(unavailable, store, live, "", {}, {}).result_int() == 503);
    std::cout << "dashboard smoke passed\n";
    myrpc::client::MethodHost hosts({{"127.0.0.1", 9001}, {"127.0.0.1", 9002}});
    assert(hosts.chooseHost() == myrpc::Address("127.0.0.1", 9001));
    assert(hosts.chooseHost() == myrpc::Address("127.0.0.1", 9002));
    for (int i = 0; i < 30; ++i) {
        auto host = hosts.chooseHost(myrpc::client::RoutingStrategy::Random);
        assert(host.second == 9001 || host.second == 9002);
    }
    hosts.removeHost({"127.0.0.1", 9002});
    assert(hosts.chooseHost(myrpc::client::RoutingStrategy::LeastUsed).second == 9001);
    post.set("X-Service-Bus-Console", "1");
    post.body() = R"({"method":"add","params":{},"callType":"sync","count":4,"routing":"least_used"})";
    int invoked = 0;
    RpcInvoker fake = [&invoked](const std::string&, const Json::Value&, const std::string&,
                                  myrpc::Address& addr, myrpc::client::RoutingStrategy strategy) {
        assert(strategy == myrpc::client::RoutingStrategy::LeastUsed);
        addr = {"127.0.0.1", 9001}; ++invoked;
        return RpcResult{200, "", Json::Value(invoked)};
    };
    auto batch = handle(post, store, live, "", {}, fake);
    assert(batch.result_int() == 200 && invoked == 4);
    assert(batch.body().find("\"count\":4") != std::string::npos);
    post.body() = R"({"method":"add","params":{},"callType":"sync","count":101})";
    assert(handle(post, store, live, "", {}, fake).result_int() == 400);

    // 验证自适应选路五项反馈指标与异常节点隔离/限频探测恢复
    myrpc::client::MethodHost adaptive({{"127.0.0.1", 9101}, {"127.0.0.1", 9102}});
    myrpc::Address fast{"127.0.0.1", 9101}, bad{"127.0.0.1", 9102};
    adaptive.recordFeedback(fast, 1.0, true, false);
    adaptive.recordFeedback(bad, 20.0, false, false);
    adaptive.recordFeedback(bad, 20.0, false, false);
    adaptive.recordFeedback(bad, 20.0, false, false);
    auto fb = adaptive.feedbackSnapshot();
    assert(fb.size() == 2);
    for (const auto& item : fb) {
        if (item.host == bad) {
            assert(item.consecutive_failures == 3);
            assert(item.failure_rate == 1.0);
            assert(item.state == myrpc::client::NodeHealthState::CoolingDown);
        }
    }
    // 冷却期内应完全避开异常节点，全部选到健康节点
    for (int i = 0; i < 20; ++i) {
        assert(adaptive.chooseHost(myrpc::client::RoutingStrategy::Adaptive) == fast);
    }

    // 验证冷却到期后限量单请求探测锁 (Probing) 与成功恢复 (Healthy) + EWMA 更新
    adaptive.recordFeedback(fast, 3.0, true, false);
    for (const auto& item : adaptive.feedbackSnapshot()) {
        if (item.host == fast) {
            // 1.0 -> 0.3 * 3.0 + 0.7 * 1.0 = 1.6
            assert(item.avg_latency_ms > 1.55 && item.avg_latency_ms < 1.65);
        }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2050));
    // 到期后第 1 个请求进入 Probing 放行给 bad，同时紧接着的第 2 个并发请求受探测锁保护直接走 fast
    assert(adaptive.beginCall(myrpc::client::RoutingStrategy::Adaptive) == bad);
    assert(adaptive.beginCall(myrpc::client::RoutingStrategy::Adaptive) == fast);
    // 模拟探测请求成功返回：清除历史失败窗口并恢复 Healthy
    adaptive.recordFeedback(bad, 1.2, true, true);
    for (const auto& item : adaptive.feedbackSnapshot()) {
        if (item.host == bad) {
            assert(item.state == myrpc::client::NodeHealthState::Healthy);
            assert(item.consecutive_failures == 0);
            assert(item.failure_rate == 0.0);
        }
    }

    // 验证参数校验错误（count_as_node_failure=false）仅释放并发槽位，不惩罚健康节点
    myrpc::client::MethodHost param_guard({fast});
    auto picked = param_guard.beginCall(myrpc::client::RoutingStrategy::Adaptive);
    assert(picked == fast);
    param_guard.recordFeedback(fast, 0.4, false, true, false);
    for (const auto& item : param_guard.feedbackSnapshot()) {
        assert(item.state == myrpc::client::NodeHealthState::Healthy);
        assert(item.consecutive_failures == 0);
        assert(item.failure_rate == 0.0);
        assert(item.inflight == 0);
    }

    // 验证多消费者 MultiRpcInvoker 与新增 API (/api/overview, /api/consumers, /api/benchmark/history, /api/topics/:t/messages)
    Request overview{http::verb::get, "/api/overview", 11};
    auto ov_res = handle(overview, store, live, "");
    assert(ov_res.result_int() == 200 && ov_res.body().find("\"method_count\":1") != std::string::npos);

    Request consumers{http::verb::get, "/api/consumers", 11};
    assert(handle(consumers, store, live, "").result_int() == 200);

    Request bench_hist{http::verb::get, "/api/benchmark/history", 11};
    assert(handle(bench_hist, store, live, "").result_int() == 200);

    Request topic_msgs{http::verb::get, "/api/topics/orders/messages", 11};
    assert(handle(topic_msgs, store, live, "").result_int() == 200);

    std::string captured_cid;
    MultiRpcInvoker multi = [&captured_cid](const std::string& cid, const std::string&, const Json::Value&,
                                            const std::string&, myrpc::Address& addr, myrpc::client::RoutingStrategy) {
        captured_cid = cid;
        addr = {"127.0.0.1", 8083};
        return RpcResult{200, "", Json::Value(42)};
    };
    post.body() = R"({"clientId":"order-consumer","method":"add","params":{"a":1,"b":2},"callType":"sync"})";
    auto m_res = handle(post, store, live, "", {}, {}, nullptr, nullptr, multi);
    assert(m_res.result_int() == 200 && captured_cid == "order-consumer");
    post.body() = R"({"clientId":"unknown-cli","method":"add","params":{},"callType":"sync"})";
    assert(handle(post, store, live, "", {}, {}, nullptr, nullptr, multi).result_int() == 400);

    // 验证批量调用部分节点失败时返回明确汇总 error 且 all_invalid_params=false
    int seq = 0;
    MultiRpcInvoker mixed = [&seq](const std::string&, const std::string&, const Json::Value&,
                                   const std::string&, myrpc::Address& addr, myrpc::client::RoutingStrategy) {
        addr = {"127.0.0.1", (++seq % 2 == 0) ? 8085 : 8083};
        if (seq % 2 == 0) return RpcResult{502, "服务提供端故障 (RCODE_INTERNAL_ERROR)", Json::Value()};
        return RpcResult{200, "", Json::Value(10)};
    };
    post.body() = R"({"clientId":"gateway-console","method":"add","params":{"a":1,"b":2},"callType":"future","count":4})";
    auto mix_res = handle(post, store, live, "", {}, {}, nullptr, nullptr, mixed);
    assert(mix_res.result_int() == 200);
    assert(mix_res.body().find("\"succeeded\":2") != std::string::npos);
    assert(mix_res.body().find("\"failed\":2") != std::string::npos);
    assert(mix_res.body().find("\"all_invalid_params\":false") != std::string::npos);
    assert(mix_res.body().find("RCODE_INTERNAL_ERROR") != std::string::npos);

    std::cout << "adaptive routing & extended dashboard smoke passed\n";
}
