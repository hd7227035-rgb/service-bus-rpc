#include <boost/asio.hpp>
// 注册中心入口：TCP 默认 8081，HTTP/前端为下一端口；MySQL 仅在设置 SERVICE_BUS_DB_NAME 时启用。
#include <boost/beast.hpp>
#include "beast_dashboard.hpp"
#include "source/server/rpc_server.hpp"
#ifdef SERVICE_BUS_HAS_MYSQL
#include "source/database/mysql_service_store.hpp"
#endif
#include <cstdlib>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    int port = argc > 1 ? std::atoi(argv[1]) : 8081;
    if (port < 1 || port > 65534) {
        std::cerr << "注册端口须在 1..65534 范围内（HTTP 使用下一端口）\n";
        return 1;
    }
    std::shared_ptr<myrpc::database::ServiceStore> store;
#ifdef SERVICE_BUS_HAS_MYSQL
    if (const char* db = std::getenv("SERVICE_BUS_DB_NAME")) {
        const char* host = std::getenv("SERVICE_BUS_DB_HOST");
        const char* user = std::getenv("SERVICE_BUS_DB_USER");
        const char* pass = std::getenv("SERVICE_BUS_DB_PASSWORD");
        if (!user) { std::cerr << "请设置 SERVICE_BUS_DB_USER\n"; return 1; }
        try {
            store = std::make_shared<myrpc::database::MySQLServiceStore>(
                host ? host : (pass ? "127.0.0.1" : "localhost"), 3306, user, pass ? pass : "", db);
        } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
    }
#else
    if (std::getenv("SERVICE_BUS_DB_NAME")) {
        std::cerr << "当前构建未启用 MySQL 支持\n"; return 1;
    }
#endif
    if (!store) store = std::make_shared<myrpc::database::MemoryServiceStore>();
    myrpc::server_logger->INFO("管理数据存储模式: %s",
        dynamic_cast<myrpc::database::MemoryServiceStore*>(store.get())
            ? "内存（未启用 MySQL 历史持久化）" : "MySQL");

    myrpc::server::RegisterServer server({"127.0.0.1", port}, store);
    myrpc::dashboard::BenchmarkRunner bench(port, store);
    myrpc::dashboard::NodeManager nodes(port, SERVICE_BUS_BUILD_DIR);

    myrpc::dashboard::MultiRpcInvoker multi_invoker = [&bench](
            const std::string& client_id, const std::string& method,
            const Json::Value& params, const std::string& type,
            myrpc::Address& selected, myrpc::client::RoutingStrategy strategy) {
        auto rpc_client = bench.client(client_id);
        myrpc::dashboard::RpcResult result;
        auto apply_rcode_error = [&](myrpc::RCode code, const std::string& prefix) {
            if (code == myrpc::RCode::RCODE_INVALID_PARAMS) {
                result.status = 400;
                result.error = "参数校验失败 (RCODE_INVALID_PARAMS): 请检查参数名或字段类型";
            } else if (code == myrpc::RCode::RCODE_NOT_FOUND_SERVICE) {
                result.status = 404;
                result.error = "服务方法未找到 (RCODE_NOT_FOUND_SERVICE)";
            } else if (code == myrpc::RCode::RCODE_DISCONNECTED) {
                result.status = 502;
                result.error = "RPC 连接已断开或请求超时 (RCODE_DISCONNECTED)";
            } else if (code == myrpc::RCode::RCODE_INTERNAL_ERROR) {
                result.status = 502;
                result.error = "服务提供端执行内部错误 (RCODE_INTERNAL_ERROR)";
            } else {
                result.status = 502;
                result.error = prefix + ": " + myrpc::errReason(code);
            }
        };
        try {
            if (type == "sync") {
                myrpc::RCode rcode = myrpc::RCode::RCODE_INTERNAL_ERROR;
                if (rpc_client->call(method, params, result.value, selected, strategy, &rcode)) {
                    result.status = 200;
                } else {
                    apply_rcode_error(rcode, "RPC 同步调用失败");
                }
            } else if (type == "future") {
                myrpc::client::RpcCaller::JsonRspFuture future;
                if (!rpc_client->call(method, params, future, selected, strategy)) {
                    result.error = "RPC Future 请求发送失败";
                } else if (future.wait_for(std::chrono::milliseconds(5000)) != std::future_status::ready) {
                    result.status = 504;
                    result.error = "RPC Future 调用超时 (5000ms)";
                } else {
                    try {
                        result.value = future.get();
                        result.status = 200;
                    } catch (const std::exception& fe) {
                        std::string msg = fe.what();
                        if (msg.find("Invalid RPC parameters") != std::string::npos)
                            apply_rcode_error(myrpc::RCode::RCODE_INVALID_PARAMS, "RPC Future 调用失败");
                        else if (msg.find("No corresponding service") != std::string::npos)
                            apply_rcode_error(myrpc::RCode::RCODE_NOT_FOUND_SERVICE, "RPC Future 调用失败");
                        else if (msg.find("disconnected") != std::string::npos)
                            apply_rcode_error(myrpc::RCode::RCODE_DISCONNECTED, "RPC Future 调用失败");
                        else {
                            result.status = 502;
                            result.error = std::string("RPC Future 调用失败: ") + msg;
                        }
                    }
                }
            } else {
                struct CbOutcome {
                    bool ok = false;
                    myrpc::RCode code = myrpc::RCode::RCODE_INTERNAL_ERROR;
                    Json::Value value;
                };
                auto done = std::make_shared<std::promise<CbOutcome>>();
                auto future = done->get_future();
                if (!rpc_client->callWithDetail(method, params,
                        [done](bool ok, myrpc::RCode code, const Json::Value& value) {
                            try { done->set_value({ok, code, value}); } catch (...) {}
                        }, selected, strategy)) {
                    result.error = "RPC 回调调用发送失败";
                } else if (future.wait_for(std::chrono::milliseconds(5000)) != std::future_status::ready) {
                    result.status = 504;
                    result.error = "RPC 回调调用超时 (5000ms)";
                } else {
                    auto out = future.get();
                    if (out.ok) {
                        result.value = out.value;
                        result.status = 200;
                    } else {
                        apply_rcode_error(out.code, "RPC 回调调用失败");
                    }
                }
            }
        } catch (const std::exception& e) { result.error = e.what(); }
        return result;
    };

    std::thread http([&] {
        try {
            myrpc::dashboard::serve(
                port + 1, store, [&server] { return server.liveSnapshot(); },
                SERVICE_BUS_FRONTEND_DIST, [&server] { return server.healthSnapshot(); },
                {}, &bench, &nodes, multi_invoker);
        } catch (const std::exception& e) {
            std::cerr << "HTTP 启动失败: " << e.what() << '\n';
            std::exit(1);
        }
    });
    http.detach();
    std::cout << "注册中心监听 0.0.0.0:" << port << "，管理页 http://127.0.0.1:" << port + 1 << "/" << std::endl;
    server.start();
}
