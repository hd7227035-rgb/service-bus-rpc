#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include "../source/server/rpc_server.hpp"
#include "../source/client/rpc_client.hpp"
#ifdef SERVICE_BUS_HAS_MYSQL
#include "../source/database/mysql_service_store.hpp"
#endif
#include <jsoncpp/json/json.h>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

namespace {
std::string toJsonString(const Json::Value& value) {
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, value);
}

bool parseJsonObject(const std::string& raw, Json::Value& out) {
    Json::CharReaderBuilder reader;
    std::istringstream input(raw);
    std::string errors;
    return Json::parseFromStream(reader, input, &out, &errors) && out.isObject();
}

void serveTopicControl(int http_port, int topic_tcp_port,
                       myrpc::server::TopicServer& server,
                       const std::shared_ptr<myrpc::database::ServiceStore>& store,
                       bool mysql_enabled) {
    boost::asio::io_context ioc;
    tcp::acceptor acceptor(ioc, {boost::asio::ip::make_address("127.0.0.1"),
                                 static_cast<unsigned short>(http_port)});
    auto client_mutex = std::make_shared<std::mutex>();
    std::shared_ptr<myrpc::client::TopicClient> admin_client;

    auto ensure_client = [&]() -> std::shared_ptr<myrpc::client::TopicClient> {
        std::lock_guard<std::mutex> lock(*client_mutex);
        if (!admin_client || !admin_client->connected()) {
            admin_client = std::make_shared<myrpc::client::TopicClient>("127.0.0.1", topic_tcp_port);
        }
        return admin_client;
    };

    for (;;) {
        tcp::socket socket(ioc);
        acceptor.accept(socket);
        std::thread([socket = std::move(socket), &server, &store, mysql_enabled,
                     topic_tcp_port, ensure_client]() mutable {
            try {
                beast::tcp_stream stream(std::move(socket));
                stream.expires_after(std::chrono::seconds(5));
                beast::flat_buffer buffer;
                http::request_parser<http::string_body> parser;
                parser.body_limit(8192);
                http::read(stream, buffer, parser);
                const auto& req = parser.get();

                http::response<http::string_body> res{http::status::ok, req.version()};
                res.set(http::field::server, "ServiceBusTopicServer");
                res.set(http::field::content_type, "application/json; charset=utf-8");
                res.keep_alive(false);

                std::string path(req.target());
                if (req.method() == http::verb::post &&
                    (req[http::field::content_type] != "application/json" ||
                     req["X-Service-Bus-Console"] != "1" ||
                     req.body().size() > 4096)) {
                    res.result(http::status::forbidden);
                    res.body() = "{\"error\":\"invalid request\"}";
                    res.prepare_payload();
                    http::write(stream, res);
                    return;
                }

                if (path == "/status" && req.method() == http::verb::get) {
                    Json::Value out(Json::objectValue);
                    out["online"] = true;
                    out["port"] = topic_tcp_port;
                    out["connected_subscribers"] = Json::UInt64(server.connectedSubscribers());
                    out["topic_count"] = Json::UInt64(server.liveSnapshot().size());
                    out["storage"] = mysql_enabled ? "mysql" : "memory";
                    res.body() = toJsonString(out);
                } else if (path == "/topics" && req.method() == http::verb::get) {
                    Json::Value rows(Json::arrayValue);
                    for (const auto& info : server.liveSnapshot()) {
                        Json::Value item(Json::objectValue);
                        item["topic"] = info.topic;
                        item["subscribers"] = Json::UInt64(info.subscribers);
                        item["messages"] = Json::UInt64(info.messages);
                        item["last_published"] = info.last_published;
                        rows.append(item);
                    }
                    Json::Value out(Json::objectValue);
                    out["topics"] = rows;
                    out["online"] = true;
                    out["connected_subscribers"] = Json::UInt64(server.connectedSubscribers());
                    out["source"] = mysql_enabled ? "topic_server_mysql" : "topic_server_live";
                    res.body() = toJsonString(out);
                } else if (path == "/events" && req.method() == http::verb::get) {
                    Json::Value rows(Json::arrayValue);
                    for (const auto& ev : server.recentEvents(100)) {
                        Json::Value item(Json::objectValue);
                        item["id"] = Json::UInt64(ev.id);
                        item["topic"] = ev.topic;
                        item["type"] = ev.type;
                        item["data"] = ev.data;
                        item["created_at"] = ev.created_at;
                        rows.append(item);
                    }
                    Json::Value out(Json::objectValue);
                    out["events"] = rows;
                    out["source"] = mysql_enabled ? "topic_server_mysql" : "topic_server_live";
                    res.body() = toJsonString(out);
                } else if (path == "/messages" && req.method() == http::verb::get) {
                    Json::Value rows(Json::arrayValue);
                    for (const auto& msg : server.recentMessages("", 100)) {
                        Json::Value item(Json::objectValue);
                        item["id"] = Json::UInt64(msg.id);
                        item["topic"] = msg.topic;
                        item["message"] = msg.message;
                        item["publisher"] = msg.publisher;
                        item["published_at"] = msg.published_at;
                        rows.append(item);
                    }
                    Json::Value out(Json::objectValue);
                    out["messages"] = rows;
                    res.body() = toJsonString(out);
                } else if (req.method() == http::verb::post &&
                           (path == "/create-topic" || path == "/delete-topic" || path == "/publish")) {
                    Json::Value body;
                    if (!parseJsonObject(req.body(), body) || !body["topic"].isString() ||
                        body["topic"].asString().empty() || body["topic"].asString().size() > 128) {
                        res.result(http::status::bad_request);
                        res.body() = "{\"success\":false,\"error\":\"invalid topic\"}";
                    } else {
                        const std::string topic = body["topic"].asString();
                        auto client = ensure_client();
                        bool ok = false;
                        if (client && client->connected()) {
                            if (path == "/create-topic") {
                                ok = client->topicCreate(topic, "TopicServer 控制台");
                            } else if (path == "/delete-topic") {
                                ok = client->topicRemove(topic, "TopicServer 控制台");
                            } else {
                                if (!body["message"].isString() || body["message"].asString().size() > 1024) {
                                    res.result(http::status::bad_request);
                                    res.body() = "{\"success\":false,\"error\":\"invalid message\"}";
                                    res.prepare_payload();
                                    http::write(stream, res);
                                    return;
                                }
                                const bool no_local = body.get("no_local", false).asBool();
                                ok = client->topicPublish(topic, body["message"].asString(), "TopicServer 控制台", no_local);
                            }
                        }
                        Json::Value out(Json::objectValue);
                        out["success"] = ok;
                        out["topic"] = topic;
                        if (!ok) out["error"] = "主题操作失败（请检查主题是否存在或服务状态）";
                        res.body() = toJsonString(out);
                    }
                } else {
                    res.result(http::status::not_found);
                    res.body() = "{\"error\":\"not found\"}";
                }
                res.prepare_payload();
                http::write(stream, res);
            } catch (const std::exception&) {
            }
        }).detach();
    }
}
} // namespace

int main(int argc, char* argv[]) {
    myrpc::initLoggers();

    if (argc < 2) {
        std::cerr << "用法: " << argv[0] << " <端口> [mysql]\n";
        std::cerr << "示例: " << argv[0] << " 18086\n";
        std::cerr << "示例: " << argv[0] << " 18086 mysql\n";
        return 1;
    }

    int port = std::atoi(argv[1]);
    if (port <= 0 || port >= 65535) {
        std::cerr << "无效端口 (须在 1..65534 范围内): " << port << "\n";
        return 1;
    }

    std::shared_ptr<myrpc::database::ServiceStore> store;
    bool mysql_enabled = false;
#ifdef SERVICE_BUS_HAS_MYSQL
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
                host, db_port, user, password, database, false);
            mysql_enabled = true;
            std::cout << "主题持久化: MySQL (" << user << "@" << host << ":" << db_port << "/" << database << ")\n";
        } catch (const std::exception& e) {
            std::cerr << "MySQL 连接失败: " << e.what() << "\n";
            std::cerr << "继续使用内存模式\n";
            store = std::make_shared<myrpc::database::MemoryServiceStore>();
        }
    } else
#endif
    {
        store = std::make_shared<myrpc::database::MemoryServiceStore>();
        std::cout << "主题持久化: 内存模式（不跨进程保存）\n";
    }

    myrpc::server::TopicServer server({"0.0.0.0", port}, store);
    std::thread http_thread([&] {
        try {
            serveTopicControl(port + 1, port, server, store, mysql_enabled);
        } catch (const std::exception& e) {
            std::cerr << "主题 HTTP 控制端口启动失败: " << e.what() << '\n';
        }
    });
    http_thread.detach();

    std::cout << "主题发布订阅服务启动: 0.0.0.0:" << port
              << "，控制查询接口 http://127.0.0.1:" << (port + 1) << "/status" << std::endl;
    server.start();
    return 0;
}
