#include "source/client/rpc_client.hpp"
#include <iostream>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    const bool distributed = argc > 1 && std::string(argv[1]) == "--registry";
    if ((distributed && argc != 3) || (!distributed && argc > 2)) {
        std::cerr << "用法: rpc_client_example [服务端口] 或 rpc_client_example --registry 注册中心端口\n";
        return 1;
    }
    const int port = std::atoi(distributed ? argv[2] : argc > 1 ? argv[1] : "8082");
    if (port < 1 || port > 65535) return 1;
    myrpc::client::RpcClient client(distributed, "127.0.0.1", port);
    Json::Value params(Json::objectValue), result;
    params["a"] = 2;
    params["b"] = 3;
    if (!client.call("add", params, result) || result.asInt() != 5) {
        std::cerr << "RPC 调用失败或结果错误\n";
        return 1;
    }
    std::cout << "add(2,3) = " << result.asInt() << '\n';
}
