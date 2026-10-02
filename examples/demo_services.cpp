#include "source/server/rpc_server.hpp"
#include <cstdlib>
#include <iostream>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    if (argc != 4 || std::string(argv[1]) != "--registry") {
        std::cerr << "用法: demo_services --registry 服务端口 注册中心端口\n";
        return 1;
    }
    int port = std::atoi(argv[2]), registry = std::atoi(argv[3]);
    if (port < 1 || port > 65535 || registry < 1 || registry > 65535) return 1;
    myrpc::server::RpcServer server({"127.0.0.1", port}, true, {"127.0.0.1", registry});
    using myrpc::server::VType;
    myrpc::server::SDescribeBuilder builder;
    builder.setMethod("join_text");
    builder.setParamDescribe("left", VType::STRING);
    builder.setParamDescribe("right", VType::STRING);
    builder.setResultType(VType::STRING);
    builder.setServiceCallBack([](const Json::Value& p, Json::Value& result) {
        result = p["left"].asString() + p["right"].asString();
    });
    server.registryMethod(builder.build());
    myrpc::server::SDescribeBuilder sum;
    sum.setMethod("sum_array");
    sum.setParamDescribe("values", VType::ARRAY);
    sum.setResultType(VType::INTEGRAL);
    sum.setServiceCallBack([](const Json::Value& p, Json::Value& result) {
        int value = 0;
        for (const auto& element : p["values"]) if (element.isInt()) value += element.asInt();
        result = value;
    });
    server.registryMethod(sum.build());
    std::cout << "演示服务监听 127.0.0.1:" << port << std::endl;
    server.start();
}
