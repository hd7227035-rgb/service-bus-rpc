#include "source/server/rpc_server.hpp"
#include <cstdlib>
#include <iostream>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    int port = 8082;
    if (argc > 1) {
        port = std::atoi(argv[1]);
    }
    if (port < 1 || port > 65535) {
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
    myrpc::server::RpcServer server({"127.0.0.1", port});
    server.registryMethod(builder.build());
    std::cout << "RPC add 服务监听 0.0.0.0:" << port << std::endl;
    server.start();
}
