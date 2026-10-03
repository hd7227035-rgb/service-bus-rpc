#include <boost/asio.hpp>
// 订阅客户端：原有 MuduoClient/TopicManager 执行主题操作，Beast HTTP 仅供本机控制台代理调用。
// /status 返回客户端名、主题 TCP 连接与已收消息数；进程内订阅/消息退出丢失。详见 CONSOLE_HANDOFF.md。
#include <boost/beast.hpp>
#include <jsoncpp/json/json.h>
#include <iostream>
#include <deque>
#include <mutex>
#include <atomic>
#include <thread>
#include <unordered_set>
#include <chrono>
#include <iomanip>
#include <sstream>

#include "../source/client/rpc_topic.hpp"
#include "../source/common/net.hpp"
#include "../source/common/dispatcher.hpp"
#include "../source/common/detail.hpp"

namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

std::mutex g_msg_mutex;
std::deque<std::tuple<std::string, std::string, std::string>> g_messages; // topic, message, timestamp
std::atomic<int> g_received_count{0};

std::mutex g_subscriptions_mutex;
std::unordered_set<std::string> g_subscriptions; // 当前订阅的主题列表

std::string getCurrentTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    std::stringstream ss;
    ss << std::put_time(std::localtime(&time_t), "%Y-%m-%d %H:%M:%S");
    return ss.str();
}

class ControlServer {
public:
    ControlServer(myrpc::client::TopicManager::ptr topic_mgr,
                  myrpc::BaseClient::ptr client, int port, std::string name)
        : topic_mgr_(topic_mgr), client_(client), port_(port), name_(std::move(name)) {}

    void run() {
        boost::asio::io_context ioc;
        tcp::acceptor acceptor{ioc, {boost::asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port_)}};

        for (;;) {
            tcp::socket socket{ioc};
            acceptor.accept(socket);

            std::thread([this, socket = std::move(socket)]() mutable {
                handleRequest(std::move(socket));
            }).detach();
        }
    }

private:
    void handleRequest(tcp::socket socket) {
        try {
            beast::tcp_stream stream(std::move(socket));
            beast::flat_buffer buffer;
            http::request<http::string_body> req;
            http::read(stream, buffer, req);

            http::response<http::string_body> res{http::status::ok, req.version()};
            res.set(http::field::server, "TopicSubscriber");
            res.set(http::field::content_type, "application/json");
            res.keep_alive(false);
            std::string path(req.target());
            if (req.method() == http::verb::post &&
                (req[http::field::content_type] != "application/json" || req["X-Service-Bus-Console"] != "1" || req.body().size() > 4096)) {
                res.result(http::status::forbidden);
                res.body() = "{\"error\":\"invalid request\"}";
                res.prepare_payload();
                http::write(stream, res);
                return;
            }

            if (path == "/subscribe" && req.method() == http::verb::post) {
                Json::Value body;
                Json::Reader reader;
                reader.parse(req.body(), body);
                std::string topic = body["topic"].asString();

                // 使用 client_->connection() 获取 BaseConnection
                auto conn = client_->connection();
                bool success = topic_mgr_->topicSubscribe(conn, topic,
                    [topic](const std::string&, const std::string& msg) {
                        std::lock_guard<std::mutex> lock(g_msg_mutex);
                        g_messages.push_front({topic, msg, getCurrentTimestamp()});
                        if (g_messages.size() > 200) g_messages.pop_back();
                        g_received_count++;
                        std::cout << "[" << topic << "] 收到消息: " << msg << std::endl;
                    });

                if (success) {
                    std::lock_guard<std::mutex> lock(g_subscriptions_mutex);
                    g_subscriptions.insert(topic);
                }

                Json::Value result;
                result["success"] = success;
                result["topic"] = topic;
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else if (path == "/unsubscribe" && req.method() == http::verb::post) {
                Json::Value body;
                Json::Reader reader;
                reader.parse(req.body(), body);
                std::string topic = body["topic"].asString();

                auto conn = client_->connection();
                topic_mgr_->topicCancel(conn, topic);

                {
                    std::lock_guard<std::mutex> lock(g_subscriptions_mutex);
                    g_subscriptions.erase(topic);
                }

                Json::Value result;
                result["success"] = true;
                result["topic"] = topic;
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else if (path == "/messages") {
                Json::Value result(Json::arrayValue);
                std::lock_guard<std::mutex> lock(g_msg_mutex);
                for (const auto& msg : g_messages) {
                    Json::Value item;
                    item["topic"] = std::get<0>(msg);
                    item["message"] = std::get<1>(msg);
                    item["time"] = std::get<2>(msg);
                    result.append(item);
                }
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else if (path == "/status") {
                Json::Value result;
                result["connected"] = client_->connected();
                result["received"] = g_received_count.load();
                result["name"] = name_;
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else if (path == "/subscriptions") {
                // 获取当前订阅的主题列表
                Json::Value result(Json::arrayValue);
                std::lock_guard<std::mutex> lock(g_subscriptions_mutex);
                for (const auto& topic : g_subscriptions) {
                    result.append(topic);
                }
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else if (path == "/create-topic" && req.method() == http::verb::post) {
                Json::Value body;
                Json::Reader reader;
                reader.parse(req.body(), body);
                std::string topic = body["topic"].asString();

                auto conn = client_->connection();
                bool success = topic_mgr_->topicCreate(conn, topic);

                Json::Value result;
                result["success"] = success;
                result["topic"] = topic;
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else if (path == "/publish" && req.method() == http::verb::post) {
                Json::Value body;
                Json::Reader reader;
                reader.parse(req.body(), body);
                std::string topic = body["topic"].asString();
                std::string message = body["message"].asString();

                auto conn = client_->connection();
                bool success = topic_mgr_->topicPublish(conn, topic, message);

                Json::Value result;
                result["success"] = success;
                result["topic"] = topic;
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else if (path == "/delete-topic" && req.method() == http::verb::post) {
                Json::Value body;
                Json::Reader reader;
                reader.parse(req.body(), body);
                std::string topic = body["topic"].asString();

                auto conn = client_->connection();
                bool success = topic_mgr_->topicRemove(conn, topic);

                Json::Value result;
                result["success"] = success;
                result["topic"] = topic;
                Json::FastWriter writer;
                res.body() = writer.write(result);
            }
            else {
                res.result(http::status::not_found);
                res.body() = "{\"error\":\"Not found\"}";
            }

            res.prepare_payload();
            http::write(stream, res);
        } catch (const std::exception& e) {
            std::cerr << "控制请求处理失败: " << e.what() << std::endl;
        }
    }

    myrpc::client::TopicManager::ptr topic_mgr_;
    myrpc::BaseClient::ptr client_;
    int port_;
    std::string name_;
};

int main(int argc, char* argv[]) {
    if (argc < 3) {
        std::cerr << "用法: " << argv[0] << " <主题服务端口> --control-port <控制端口> [--name <名称>]\n";
        return 1;
    }

    int topic_port = std::atoi(argv[1]);
    int control_port = 0;
    std::string name = "subscriber";

    for (int i = 2; i < argc; ++i) {
        if (std::string(argv[i]) == "--control-port" && i + 1 < argc) {
            control_port = std::atoi(argv[++i]);
        } else if (std::string(argv[i]) == "--name" && i + 1 < argc) {
            name = argv[++i];
        }
    }

    if (control_port == 0) {
        std::cerr << "必须指定 --control-port\n";
        return 1;
    }

    myrpc::initLoggers();

    // 创建 Requestor 和 TopicManager
    auto requestor = std::make_shared<myrpc::client::Requestor>();
    auto topic_mgr = std::make_shared<myrpc::client::TopicManager>(requestor);

    // 创建 Dispatcher 用于消息分发
    auto dispatcher = std::make_shared<myrpc::Dispatcher>();

    // 注册响应处理
    auto rsp_cb = std::bind(&myrpc::client::Requestor::onResponse, requestor.get(),
                            std::placeholders::_1, std::placeholders::_2);
    dispatcher->registerHandler<myrpc::BaseMessage>(myrpc::MsgType::RSP_TOPIC, rsp_cb);

    // 注册主题发布处理
    auto pub_cb = std::bind(&myrpc::client::TopicManager::onPublish, topic_mgr.get(),
                            std::placeholders::_1, std::placeholders::_2);
    dispatcher->registerHandler<myrpc::TopicRequest>(myrpc::MsgType::REQ_TOPIC, pub_cb);

    // 使用原有的 MuduoClient 创建连接
    auto client = myrpc::ClientFactory::create<myrpc::MuduoClient>("127.0.0.1", topic_port);

    // 设置消息回调
    auto msg_cb = std::bind(&myrpc::Dispatcher::onMessage, dispatcher.get(),
                           std::placeholders::_1, std::placeholders::_2);
    client->setMessageCallBack(msg_cb);

    // 原有 MuduoClient::connect() 在收到连接回调前会阻塞；不要 detach 后
    // 在 500ms 后销毁 client，否则重试线程仍可能访问已析构的对象。
    client->connect();
    if (!client->connected()) {
        std::cerr << "无法连接到主题服务 127.0.0.1:" << topic_port << "\n";
        return 1;
    }

    std::cout << "订阅客户端 [" << name << "] 已启动\n";
    std::cout << "主题服务: 127.0.0.1:" << topic_port << "\n";
    std::cout << "控制端口: " << control_port << "\n";
    std::cout << "等待控制台指令...\n";

    // 启动控制服务器
    ControlServer server(topic_mgr, client, control_port, name);
    server.run();

    return 0;
}
