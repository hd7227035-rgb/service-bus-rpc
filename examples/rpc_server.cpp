#include "source/server/rpc_server.hpp"
#include <cstdlib>
#include <iostream>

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
    myrpc::server::SDescribeBuilder builder;
    builder.setMethod("add");
    builder.setParamDescribe("a", myrpc::server::VType::INTEGRAL);
    builder.setParamDescribe("b", myrpc::server::VType::INTEGRAL);
    builder.setResultType(myrpc::server::VType::INTEGRAL);
    builder.setServiceCallBack([](const Json::Value& params, Json::Value& result) {
        result = params["a"].asInt() + params["b"].asInt();
    });
    myrpc::server::RpcServer server({"127.0.0.1", port}, distributed,
                                   {"127.0.0.1", registry_port});
    server.registryMethod(builder.build());
    std::cout << "RPC add 服务监听 0.0.0.0:" << port
              << (distributed ? "（已向注册中心注册）" : "（独立模式）") << std::endl;
    server.start();
}
