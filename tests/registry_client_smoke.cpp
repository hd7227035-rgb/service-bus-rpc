#include "source/client/rpc_client.hpp"
#include <chrono>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    int port = argc > 1 ? std::stoi(argv[1]) : 8081;
    myrpc::client::RegistryClient client("127.0.0.1", port);
    if (!client.registerMethod("__service_bus_registry_test__", {"127.0.0.1", 19872})) {
        std::cerr << "注册失败\n";
        return 1;
    }
    std::cout << "测试服务已注册" << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(12));
}
