#include "source/server/rpc_server.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
#include <vector>

class FakeConnection : public myrpc::BaseConnection {
public:
    void send(const myrpc::BaseMessage::ptr& message) override { sent.push_back(message); }
    void shutdown() override { online = false; }
    bool connected() override { return online; }
    std::vector<myrpc::BaseMessage::ptr> sent;
    bool online = true;
};

int main() {
    using namespace myrpc;
    initLoggers();
    auto conn = std::make_shared<FakeConnection>();
    auto store = std::make_shared<database::MemoryServiceStore>();
    server::PDManager registry(store);
    auto register_request = MessageFactory::create<ServiceRequest>();
    register_request->setMsgType(MsgType::REQ_SERVICE);
    register_request->setMsgId("reg-1");
    register_request->setMethod("add");
    register_request->setHost({"127.0.0.1", 8082});
    register_request->setServiceOptype(ServiceOpType::SERVICE_REGISTRY);
    assert(register_request->check());
    auto wire = register_request->serialize();
    ServiceRequest decoded;
    assert(decoded.unserialize(wire));
    assert(decoded.check() && decoded.getMethod() == "add");
    registry.onServiceRequest(conn, register_request);
    assert(store->snapshot().size() == 1 && store->snapshot()[0].online);
    assert(registry.liveSnapshot().at("add").count({"127.0.0.1", 8082}) == 1);

    auto second = std::make_shared<FakeConnection>();
    registry.onServiceRequest(second, register_request); // 同一 endpoint 多连接
    assert(store->snapshot().size() == 1 && store->snapshot()[0].online);
    registry.onServiceRequest(conn, register_request); // 同连接重复注册
    assert(store->snapshot().size() == 1);
    assert(conn->sent.size() == 2);
    assert(std::dynamic_pointer_cast<ServiceResponse>(conn->sent.back())->getRCode() == RCode::RCODE_OK);

    auto finder = std::make_shared<FakeConnection>();
    auto discover = MessageFactory::create<ServiceRequest>();
    discover->setMsgId("find-1");
    discover->setMethod("add");
    discover->setServiceOptype(ServiceOpType::SERVICE_DISCOVERY);
    registry.onServiceRequest(finder, discover);
    auto found = std::dynamic_pointer_cast<ServiceResponse>(finder->sent.back());
    assert(found && found->getHosts().size() == 1);
    registry.onConnshutdown(conn);
    assert(store->snapshot()[0].online && finder->sent.size() == 1);
    registry.onConnshutdown(second);
    assert(registry.liveSnapshot().empty());

    assert(!store->snapshot()[0].online);
    assert(finder->sent.size() == 2);
    assert(std::dynamic_pointer_cast<ServiceRequest>(finder->sent.back())->getServiceOpType() == ServiceOpType::SERVICE_OFFLINE);
    auto heartbeat_conn = std::make_shared<FakeConnection>();
    registry.onServiceRequest(heartbeat_conn, register_request);
    auto heartbeat = MessageFactory::create<ServiceRequest>();
    heartbeat->setMsgId("hb-1");
    heartbeat->setMethod("add");
    heartbeat->setHost({"127.0.0.1", 8082});
    heartbeat->setServiceOptype(ServiceOpType::SERVICE_HEARTBEAT);
    assert(heartbeat->check());
    registry.onServiceRequest(heartbeat_conn, heartbeat);
    assert(std::dynamic_pointer_cast<ServiceResponse>(heartbeat_conn->sent.back())->getRCode() == RCode::RCODE_OK);
    heartbeat->setHost({"127.0.0.1", 9999});
    registry.onServiceRequest(heartbeat_conn, heartbeat);
    assert(std::dynamic_pointer_cast<ServiceResponse>(heartbeat_conn->sent.back())->getRCode() == RCode::RCODE_NOT_FOUND_SERVICE);
    registry.checkExpired(std::chrono::steady_clock::duration::zero());
    assert(!heartbeat_conn->connected() && !store->snapshot()[0].online);
    registry.onServiceRequest(finder, discover);
    assert(std::dynamic_pointer_cast<ServiceResponse>(finder->sent.back())->getRCode() == RCode::RCODE_NOT_FOUND_SERVICE);


    server::SDescribeBuilder builder;
    builder.setMethod("add");
    builder.setParamDescribe("a", server::VType::INTEGRAL);
    builder.setParamDescribe("b", server::VType::INTEGRAL);
    builder.setResultType(server::VType::INTEGRAL);
    builder.setServiceCallBack([](const Json::Value& params, Json::Value& result) {
        result = params["a"].asInt() + params["b"].asInt();
    });
    auto collector = std::make_shared<metrics::Collector>();
    server::RpcRouter router(collector);
    router.registerService(builder.build());
    auto rpc_conn = std::make_shared<FakeConnection>();
    auto request = MessageFactory::create<RpcRequest>();
    request->setMsgId("rpc-1");
    request->setMethod("add");
    Json::Value params(Json::objectValue);
    params["a"] = 2;
    params["b"] = 3;
    request->setParameters(params);
    router.onRpcRequest(rpc_conn, request);
    auto response = std::dynamic_pointer_cast<RpcResponse>(rpc_conn->sent.back());
    assert(response && response->getRCode() == RCode::RCODE_OK && response->getResult().asInt() == 5);
    params["a"] = "invalid";
    request->setParameters(params);
    router.onRpcRequest(rpc_conn, request);
    response = std::dynamic_pointer_cast<RpcResponse>(rpc_conn->sent.back());
    assert(response && response->getRCode() == RCode::RCODE_INVALID_PARAMS);
    auto stats = collector->snapshot();
    assert(stats.at("add").total == 2 && stats.at("add").success == 1);
    assert(stats.at("add").qps_60s > 0 && stats.at("add").avg_ms >= 0);
    assert(stats.at("add").p99_ms >= 0);

    std::cout << "协议、服务注册/发现/下线、RPC 成功/参数错误通过\n";
}
