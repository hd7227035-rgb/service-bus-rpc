#include "../source/server/rpc_server.hpp"
// 主题 TCP 服务示例：与 RPC 示例节点 8083–8086 并行时使用 18086；需显式添加 mysql 参数。
// MySQL 连接失败会回退内存，两个进程的内存不共享；主题页面注意事项见 CONSOLE_HANDOFF.md。
#include "../source/database/mysql_service_store.hpp"
#include <iostream>
#include <csignal>

std::atomic<bool> running(true);

void signalHandler(int) {
    running = false;
}

int main(int argc, char* argv[]) {
    myrpc::initLoggers();

    if (argc < 2) {
        std::cerr << "用法: " << argv[0] << " <端口> [mysql]\n";
        std::cerr << "示例: " << argv[0] << " 8086\n";
        std::cerr << "示例: " << argv[0] << " 8086 mysql\n";
        return 1;
    }

    int port = std::atoi(argv[1]);
    if (port <= 0 || port > 65535) {
        std::cerr << "无效端口: " << port << "\n";
        return 1;
    }

    std::shared_ptr<myrpc::database::ServiceStore> store;
    if (argc >= 3 && std::string(argv[2]) == "mysql") {
        const char* db_host = std::getenv("SERVICE_BUS_DB_HOST");
        const char* db_port_str = std::getenv("SERVICE_BUS_DB_PORT");
        const char* db_user = std::getenv("SERVICE_BUS_DB_USER");
        const char* db_password = std::getenv("SERVICE_BUS_DB_PASSWORD");
        const char* db_name = std::getenv("SERVICE_BUS_DB_NAME");

        std::string host = db_host ? db_host : "localhost";
        unsigned int db_port = db_port_str ? std::atoi(db_port_str) : 3306;
        std::string user = db_user ? db_user : "service_bus_rpc";
        std::string password = db_password ? db_password : "";
        std::string database = db_name ? db_name : "service_bus_rpc";

        try {
            store = std::make_shared<myrpc::database::MySQLServiceStore>(
                host, db_port, user, password, database);
            std::cout << "主题持久化: MySQL (" << user << "@" << host << ":" << db_port << "/" << database << ")\n";
        } catch (const std::exception& e) {
            std::cerr << "MySQL 连接失败: " << e.what() << "\n";
            std::cerr << "继续使用内存模式\n";
            store = std::make_shared<myrpc::database::MemoryServiceStore>();
        }
    } else {
        store = std::make_shared<myrpc::database::MemoryServiceStore>();
        std::cout << "主题持久化: 内存模式（不跨进程保存）\n";
    }

    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);

    myrpc::server::TopicServer server({"0.0.0.0", port}, store);

    std::cout << "主题发布订阅服务启动: 0.0.0.0:" << port << "\n";
    std::cout << "按 Ctrl+C 停止服务\n";

    server.start();
    return 0;
}
