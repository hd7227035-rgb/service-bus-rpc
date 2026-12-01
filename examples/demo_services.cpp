#include "fault_injector.hpp"
#include "source/server/rpc_server.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>

int main(int argc, char** argv) {
    myrpc::initLoggers();
    if (argc != 4 || std::string(argv[1]) != "--registry") {
        std::cerr << "用法: demo_services --registry 服务端口 注册中心端口\n";
        return 1;
    }
    int port = std::atoi(argv[2]), registry = std::atoi(argv[3]);
    if (port < 1 || port > 65535 || registry < 1 || registry > 65535) return 1;

    auto collector = std::make_shared<myrpc::metrics::Collector>();
    auto fault = std::make_shared<myrpc::demo::FaultInjector>(port);
    fault->setCollector(collector);
    fault->startControlHttp();

    myrpc::server::RpcServer server({"127.0.0.1", port}, true, {"127.0.0.1", registry}, collector);
    using myrpc::server::VType;

    auto wrap_cb = [fault](auto fn) {
        return [fault, fn](const Json::Value& p, Json::Value& r) {
            if (!fault->beforeExecute()) {
                r = Json::nullValue;
                return;
            }
            fn(p, r);
        };
    };

    auto register_integral = [&](const std::string& name, auto callback) {
        myrpc::server::SDescribeBuilder service;
        service.setMethod(name);
        service.setParamDescribe("a", VType::INTEGRAL);
        service.setParamDescribe("b", VType::INTEGRAL);
        service.setResultType(VType::INTEGRAL);
        service.setServiceCallBack(wrap_cb(callback));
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
    max_value.setServiceCallBack(wrap_cb([](const Json::Value& p, Json::Value& r) {
        int result = 0;
        for (const auto& value : p["values"]) if (value.isInt()) result = std::max(result, value.asInt());
        r = result;
    }));
    server.registryMethod(max_value.build());

    myrpc::server::SDescribeBuilder builder;
    builder.setMethod("join_text");
    builder.setParamDescribe("left", VType::STRING);
    builder.setParamDescribe("right", VType::STRING);
    builder.setResultType(VType::STRING);
    builder.setServiceCallBack(wrap_cb([](const Json::Value& p, Json::Value& result) {
        result = p["left"].asString() + p["right"].asString();
    }));
    server.registryMethod(builder.build());

    myrpc::server::SDescribeBuilder sum;
    sum.setMethod("sum_array");
    sum.setParamDescribe("values", VType::ARRAY);
    sum.setResultType(VType::INTEGRAL);
    sum.setServiceCallBack(wrap_cb([](const Json::Value& p, Json::Value& result) {
        int value = 0;
        for (const auto& element : p["values"]) if (element.isInt()) value += element.asInt();
        result = value;
    }));
    server.registryMethod(sum.build());

    auto register_string = [&](const std::string& name, auto callback) {
        myrpc::server::SDescribeBuilder service;
        service.setMethod(name);
        service.setParamDescribe("text", VType::STRING);
        service.setResultType(VType::STRING);
        service.setServiceCallBack(wrap_cb(callback));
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
    count_items.setServiceCallBack(wrap_cb([](const Json::Value& p, Json::Value& r) {
        r = static_cast<int>(p["values"].size());
    }));
    server.registryMethod(count_items.build());

    myrpc::server::SDescribeBuilder average_array;
    average_array.setMethod("average_array");
    average_array.setParamDescribe("values", VType::ARRAY);
    average_array.setResultType(VType::NUMERIC);
    average_array.setServiceCallBack(wrap_cb([](const Json::Value& p, Json::Value& r) {
        double s = 0; int count = 0;
        for (const auto& value : p["values"]) if (value.isNumeric()) { s += value.asDouble(); ++count; }
        r = count == 0 ? 0.0 : s / count;
    }));
    server.registryMethod(average_array.build());

    // 真实业务微服务演示方法：用户信息查询、订单计价核算、库存校验
    myrpc::server::SDescribeBuilder user_info;
    user_info.setMethod("get_user_info");
    user_info.setParamDescribe("user_id", VType::INTEGRAL);
    user_info.setResultType(VType::OBJECT);
    user_info.setServiceCallBack(wrap_cb([port](const Json::Value& p, Json::Value& r) {
        int uid = p["user_id"].asInt();
        static const char* regions[] = {"华东-上海", "华北-北京", "华南-深圳", "西南-成都"};
        Json::Value obj(Json::objectValue);
        obj["user_id"] = uid;
        obj["username"] = "user_" + std::to_string(uid);
        obj["vip_level"] = (std::abs(uid) % 4) + 1;
        obj["credit_score"] = 680 + (std::abs(uid) * 17) % 120;
        obj["region"] = regions[std::abs(uid) % 4];
        obj["served_by_port"] = port;
        r = obj;
    }));
    server.registryMethod(user_info.build());

    myrpc::server::SDescribeBuilder calc_order;
    calc_order.setMethod("calc_order_price");
    calc_order.setParamDescribe("unit_price", VType::NUMERIC);
    calc_order.setParamDescribe("quantity", VType::INTEGRAL);
    calc_order.setParamDescribe("vip_level", VType::INTEGRAL);
    calc_order.setResultType(VType::OBJECT);
    calc_order.setServiceCallBack(wrap_cb([port](const Json::Value& p, Json::Value& r) {
        double unit_price = p["unit_price"].asDouble();
        int quantity = std::max(0, p["quantity"].asInt());
        int vip = std::max(0, std::min(5, p["vip_level"].asInt()));
        double subtotal = unit_price * quantity;
        double rate = 1.0 - vip * 0.05;
        double final_price = std::round(subtotal * rate * 100.0) / 100.0;
        Json::Value obj(Json::objectValue);
        obj["subtotal"] = std::round(subtotal * 100.0) / 100.0;
        obj["discount_rate"] = rate;
        obj["final_price"] = final_price;
        obj["currency"] = "CNY";
        obj["served_by_port"] = port;
        r = obj;
    }));
    server.registryMethod(calc_order.build());

    myrpc::server::SDescribeBuilder check_inv;
    check_inv.setMethod("check_inventory");
    check_inv.setParamDescribe("sku", VType::STRING);
    check_inv.setParamDescribe("quantity", VType::INTEGRAL);
    check_inv.setResultType(VType::OBJECT);
    check_inv.setServiceCallBack(wrap_cb([port](const Json::Value& p, Json::Value& r) {
        std::string sku = p["sku"].asString();
        int qty = p["quantity"].asInt();
        size_t hash = 0;
        for (unsigned char c : sku) hash = hash * 131 + c;
        int available = 20 + static_cast<int>(hash % 200);
        Json::Value obj(Json::objectValue);
        obj["sku"] = sku;
        obj["requested"] = qty;
        obj["available"] = available;
        obj["in_stock"] = qty > 0 && available >= qty;
        obj["warehouse"] = (hash % 2 == 0) ? "华东主仓-A1" : "华南中心仓-B3";
        obj["served_by_port"] = port;
        r = obj;
    }));
    server.registryMethod(check_inv.build());

    std::cout << "演示微服务节点监听 127.0.0.1:" << port << "（含故障注入控制端口 " << (port + 11000) << "）" << std::endl;
    server.start();
}
