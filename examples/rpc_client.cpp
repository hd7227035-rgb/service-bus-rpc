#include "source/client/rpc_client.hpp"
#include <iostream>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    const int port = argc > 1 ? std::stoi(argv[1]) : 8082;
    myrpc::client::RpcClient client(false, "127.0.0.1", port);
    Json::Value params(Json::objectValue), result;
    params["a"] = 2;
    params["b"] = 3;
    if (!client.call("add", params, result) || result.asInt() != 5) {
        std::cerr << "RPC 调用失败或结果错误\n";
        return 1;
    }
    std::cout << "add(2,3) = " << result.asInt() << '\n';
}
