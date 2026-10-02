#include "source/server/rpc_server.hpp"
#include "service_dashboard.hpp"
#include <muduo/net/EventLoopThread.h>
#include <muduo/net/http/HttpServer.h>
#ifdef SERVICE_BUS_HAS_MYSQL
#include "source/database/mysql_service_store.hpp"
#endif
#include <cstdlib>
#include <iostream>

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
        if (!user) {
            std::cerr << "请设置 SERVICE_BUS_DB_USER\n";
            return 1;
        }
        try {
            store = std::make_shared<myrpc::database::MySQLServiceStore>(
                host ? host : (pass ? "127.0.0.1" : "localhost"), 3306, user, pass ? pass : "", db);
        } catch (const std::exception& e) {
            std::cerr << e.what() << '\n';
            return 1;
        }
    }
#else
    if (std::getenv("SERVICE_BUS_DB_NAME")) {
        std::cerr << "当前构建未启用 MySQL 支持\n";
        return 1;
    }
#endif
    // HTTP 仪表盘只监听回环地址；回调在独立事件循环运行，不阻塞注册中心。
    muduo::net::EventLoopThread http_thread;
    auto* http_loop = http_thread.startLoop();
    muduo::net::HttpServer http(http_loop, muduo::net::InetAddress("127.0.0.1", port + 1), "registry-dashboard");
    myrpc::server::RegisterServer server({"127.0.0.1", port}, store);
    http.setHttpCallback([store, &server](const muduo::net::HttpRequest& req, muduo::net::HttpResponse* resp) {
        myrpc::dashboard::respond(req, resp, store, [&server] { return server.liveSnapshot(); },
                                  SERVICE_BUS_FRONTEND_DIST);
    });
    http_loop->runInLoop([&http] { http.start(); });
    std::cout << "注册中心监听 0.0.0.0:" << port << "，管理页 http://127.0.0.1:" << port + 1 << "/" << std::endl;
    server.start();
}
