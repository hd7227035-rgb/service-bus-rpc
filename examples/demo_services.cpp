#include "source/server/rpc_server.hpp"
#include <cstdlib>
#include <iostream>
#include <algorithm>
#include <cctype>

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
    auto register_integral = [&](const std::string& name, auto callback) {
        myrpc::server::SDescribeBuilder service;
        service.setMethod(name);
        service.setParamDescribe("a", VType::INTEGRAL);
        service.setParamDescribe("b", VType::INTEGRAL);
        service.setResultType(VType::INTEGRAL);
        service.setServiceCallBack(callback);
        server.registryMethod(service.build());
    };
    register_integral("add", [](const Json::Value& p, Json::Value& r) {
        r = p["a"].asInt() + p["b"].asInt();
    });
    register_integral("multiply", [](const Json::Value& p, Json::Value& r) {
        r = p["a"].asInt() * p["b"].asInt();
    });
    register_integral("subtract", [](const Json::Value& p, Json::Value& r) {
        r = p["a"].asInt() - p["b"].asInt();
    });
    myrpc::server::SDescribeBuilder max_value;
    max_value.setMethod("max_value");
    max_value.setParamDescribe("values", VType::ARRAY);
    max_value.setResultType(VType::INTEGRAL);
    max_value.setServiceCallBack([](const Json::Value& p, Json::Value& r) {
        int result = 0;
        for (const auto& value : p["values"]) if (value.isInt()) result = std::max(result, value.asInt());
        r = result;
    });
    server.registryMethod(max_value.build());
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
    auto register_string = [&](const std::string& name, auto callback) {
        myrpc::server::SDescribeBuilder service;
        service.setMethod(name);
        service.setParamDescribe("text", VType::STRING);
        service.setResultType(VType::STRING);
        service.setServiceCallBack(callback);
        server.registryMethod(service.build());
    };
    register_string("reverse_text", [](const Json::Value& p, Json::Value& r) {
        std::string value = p["text"].asString();
        std::reverse(value.begin(), value.end());
        r = value;
    });
    register_string("uppercase_text", [](const Json::Value& p, Json::Value& r) {
        std::string value = p["text"].asString();
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return std::toupper(c); });
        r = value;
    });
    myrpc::server::SDescribeBuilder count_items;
    count_items.setMethod("count_items");
    count_items.setParamDescribe("values", VType::ARRAY);
    count_items.setResultType(VType::INTEGRAL);
    count_items.setServiceCallBack([](const Json::Value& p, Json::Value& r) { r = static_cast<int>(p["values"].size()); });
    server.registryMethod(count_items.build());
    myrpc::server::SDescribeBuilder average_array;
    average_array.setMethod("average_array");
    average_array.setParamDescribe("values", VType::ARRAY);
    average_array.setResultType(VType::NUMERIC);
    average_array.setServiceCallBack([](const Json::Value& p, Json::Value& r) {
        double sum = 0; int count = 0;
        for (const auto& value : p["values"]) if (value.isNumeric()) { sum += value.asDouble(); ++count; }
        r = count == 0 ? 0.0 : sum / count;
    });
    server.registryMethod(average_array.build());
    std::cout << "演示服务监听 127.0.0.1:" << port << std::endl;
    server.start();
}
