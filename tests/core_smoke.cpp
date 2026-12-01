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

    // 验证 LVProtocal 对超大/负数帧头的立即截断防御
    {
        muduo::net::Buffer bad_buf;
        bad_buf.appendInt32(1 << 20); // 1MB > 64KB
        auto wrapped = BufferFactory::create<MuduoBuffer>(&bad_buf);
        LVProtocal proto;
        assert(proto.canProcessed(wrapped));
        BaseMessage::ptr out_msg;
        assert(!proto.onMessage(wrapped, out_msg));
    }

    // 验证 Requestor 异步/回调超时清理释放资源并回调通知失败
    {
        client::Requestor req;
        auto dummy_conn = std::make_shared<FakeConnection>();
        auto dummy_msg = MessageFactory::create<RpcRequest>();
        dummy_msg->setMsgId("timeout-async-1");
        dummy_msg->setMsgType(MsgType::REQ_RPC);
        dummy_msg->setMethod("add");
        client::Requestor::AsyncFuture fut;
        assert(req.send(dummy_conn, dummy_msg, fut));

        bool cb_called = false;
        bool cb_null = false;
        auto dummy_cb_msg = MessageFactory::create<RpcRequest>();
        dummy_cb_msg->setMsgId("timeout-cb-1");
        dummy_cb_msg->setMsgType(MsgType::REQ_RPC);
        dummy_cb_msg->setMethod("add");
        assert(req.send(dummy_conn, dummy_cb_msg, [&](const BaseMessage::ptr& m) {
            cb_called = true;
            cb_null = (m == nullptr);
        }));
        assert(req.pruneExpired(0) == 2);
        assert(cb_called && cb_null);
        bool threw = false;
        try { fut.get(); } catch (...) { threw = true; }
        assert(threw);
    }

    // 验证 TopicManager 创建、订阅、广播与断线自动清理
    {
        server::TopicManager tm;
        auto sub_conn = std::make_shared<FakeConnection>();
        auto make_topic_req = [](const std::string& id, TopicOpType op, const std::string& key, const std::string& body = "") {
            auto r = MessageFactory::create<TopicRequest>();
            r->setMsgId(id);
            r->setMsgType(MsgType::REQ_TOPIC);
            r->setTopicOptype(op);
            r->setTopicKey(key);
            if (!body.empty()) r->setTopicMsg(body);
            return r;
        };
        auto c_req = make_topic_req("t1", TopicOpType::TOPIC_CREATE, "orders");
        tm.onTopicRequest(sub_conn, c_req);
        auto s_req = make_topic_req("t2", TopicOpType::TOPIC_SUBSCRIBE, "orders");
        tm.onTopicRequest(sub_conn, s_req);
        auto p_req = make_topic_req("t3", TopicOpType::TOPIC_PUBLISH, "orders", "hello");
        p_req->setActor("Client-2");
        tm.onTopicRequest(sub_conn, p_req);
        assert(tm.liveSnapshot().size() == 1 && tm.liveSnapshot()[0].messages == 1);
        assert(tm.recentMessages("orders", 10)[0].publisher == "Client-2");
        assert(tm.recentEvents(10)[0].data.find("Client-2:") != std::string::npos);
        assert(tm.connectedSubscribers() == 1);
        auto sub_conn2 = std::make_shared<FakeConnection>();
        auto s_req2 = make_topic_req("t2b", TopicOpType::TOPIC_SUBSCRIBE, "orders");
        tm.onTopicRequest(sub_conn2, s_req2);
        auto before_self = sub_conn->sent.size();
        auto before_peer = sub_conn2->sent.size();
        auto p_req_nl = make_topic_req("t4", TopicOpType::TOPIC_PUBLISH, "orders", "no-self");
        p_req_nl->setActor("Client-1");
        p_req_nl->setNoLocal(true);
        tm.onTopicRequest(sub_conn, p_req_nl);
        // 仅收到 RSP_TOPIC 响应，未收到自身回环广播 (before_self + 1)，对端收到广播 (before_peer + 1)
        assert(sub_conn->sent.size() == before_self + 1);
        assert(sub_conn2->sent.size() == before_peer + 1);
        tm.onConnshutdown(sub_conn2);
        tm.onConnshutdown(sub_conn);
        assert(tm.connectedSubscribers() == 0);
        assert(tm.liveSnapshot()[0].subscribers == 0);
    }

    // 验证 MuduoClient 对未监听端口连接不会死锁
    {
        auto t0 = std::chrono::steady_clock::now();
        MuduoClient bad_client("127.0.0.1", 59999);
        bad_client.connect();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        assert(!bad_client.connected() && elapsed < 3500);
    }

    std::cout << "协议、服务注册/发现/下线、RPC 成功/参数错误、主题与超时防死锁通过\n";
}
