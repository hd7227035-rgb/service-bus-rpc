#include "fault_injector.hpp"
#include "source/server/rpc_server.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    const bool distributed = argc > 1 && std::string(argv[1]) == "--registry";
    if ((distributed && argc != 4) || (!distributed && argc > 2)) {
        std::cerr << "用法: rpc_example [服务端口] 或 rpc_example --registry 服务端口 注册中心端口\n";
        return 1;
    }
    const int port = std::atoi(distributed ? argv[2] : argc > 1 ? argv[1] : "8082");
    const int registry_port = distributed ? std::atoi(argv[3]) : 0;
    if (port < 1 || port > 65535 || (distributed && (registry_port < 1 || registry_port > 65535))) {
        std::cerr << "端口应在 1..65535 范围内\n";
        return 1;
    }

    auto collector = std::make_shared<myrpc::metrics::Collector>();
    auto fault = std::make_shared<myrpc::demo::FaultInjector>(port);
    fault->setCollector(collector);
    if (distributed) fault->startControlHttp();

    myrpc::server::RpcServer server({"127.0.0.1", port}, distributed,
                                   {"127.0.0.1", registry_port}, collector);
    auto wrap_cb = [fault](auto fn) {
        return [fault, fn](const Json::Value& p, Json::Value& r) {
            if (!fault->beforeExecute()) {
                r = Json::nullValue;
                return;
            }
            fn(p, r);
        };
    };

    myrpc::server::SDescribeBuilder builder;
    builder.setMethod("add");
    builder.setParamDescribe("a", myrpc::server::VType::INTEGRAL);
    builder.setParamDescribe("b", myrpc::server::VType::INTEGRAL);
    builder.setResultType(myrpc::server::VType::INTEGRAL);
    builder.setServiceCallBack(wrap_cb([](const Json::Value& params, Json::Value& result) {
        result = params["a"].asInt() + params["b"].asInt();
    }));
    server.registryMethod(builder.build());

    auto register_integral = [&](const std::string& name, auto callback) {
        myrpc::server::SDescribeBuilder service;
        service.setMethod(name);
        service.setParamDescribe("a", myrpc::server::VType::INTEGRAL);
        service.setParamDescribe("b", myrpc::server::VType::INTEGRAL);
        service.setResultType(myrpc::server::VType::INTEGRAL);
        service.setServiceCallBack(wrap_cb(callback));
        return service.build();
    };
    server.registryMethod(register_integral("multiply", [](const Json::Value& p, Json::Value& r) {
        r = p["a"].asInt() * p["b"].asInt();
    }));
    server.registryMethod(register_integral("subtract", [](const Json::Value& p, Json::Value& r) {
        r = p["a"].asInt() - p["b"].asInt();
    }));

    myrpc::server::SDescribeBuilder max_value;
    max_value.setMethod("max_value");
    max_value.setParamDescribe("values", myrpc::server::VType::ARRAY);
    max_value.setResultType(myrpc::server::VType::INTEGRAL);
    max_value.setServiceCallBack(wrap_cb([](const Json::Value& p, Json::Value& r) {
        int result = 0;
        for (const auto& value : p["values"]) if (value.isInt()) result = std::max(result, value.asInt());
        r = result;
    }));
    server.registryMethod(max_value.build());

    std::cout << "RPC 节点监听 0.0.0.0:" << port
              << "；方法: add, multiply, subtract, max_value"
              << (distributed ? "（已向注册中心注册）" : "（独立模式）") << std::endl;
    server.start();
}
