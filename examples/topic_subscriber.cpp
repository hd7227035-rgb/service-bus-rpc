#include <boost/asio.hpp>
// 订阅客户端：原有 MuduoClient/TopicManager 执行主题操作，Beast HTTP 仅供本机控制台代理调用。
#include <boost/beast.hpp>
#include <jsoncpp/json/json.h>
#include <atomic>
#include <chrono>
#include <deque>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_set>

#include "../source/client/rpc_topic.hpp"
#include "../source/common/net.hpp"
#include "../source/common/dispatcher.hpp"
#include "../source/common/detail.hpp"

namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

struct ReceivedMessage {
    uint64_t id;
    std::string topic;
    std::string message;
    std::string time;
};

std::mutex g_msg_mutex;
std::deque<ReceivedMessage> g_messages;
std::atomic<uint64_t> g_next_msg_id{0};
std::atomic<int> g_received_count{0};

std::mutex g_subscriptions_mutex;
std::unordered_set<std::string> g_subscriptions;

std::string getCurrentTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto time_t = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
    localtime_r(&time_t, &tm_buf);
    std::stringstream ss;
    ss << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S");
    return ss.str();
}

std::string toJson(const Json::Value& value) {
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, value);
}

bool parseJson(const std::string& raw, Json::Value& out) {
    Json::CharReaderBuilder reader;
    std::istringstream input(raw);
    std::string errors;
    return Json::parseFromStream(reader, input, &out, &errors) && out.isObject();
}

class ControlServer {
public:
    ControlServer(myrpc::client::TopicManager::ptr topic_mgr,
                  myrpc::BaseClient::ptr client, int port, std::string name)
        : topic_mgr_(std::move(topic_mgr)), client_(std::move(client)),
          port_(port), name_(std::move(name)) {}

    void run() {
        boost::asio::io_context ioc;
        tcp::acceptor acceptor{ioc, {boost::asio::ip::make_address("127.0.0.1"),
                                     static_cast<unsigned short>(port_)}};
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
            stream.expires_after(std::chrono::seconds(5));
            beast::flat_buffer buffer;
            http::request_parser<http::string_body> parser;
            parser.body_limit(8192);
            http::read(stream, buffer, parser);
            const auto& req = parser.get();

            http::response<http::string_body> res{http::status::ok, req.version()};
            res.set(http::field::server, "TopicSubscriber");
            res.set(http::field::content_type, "application/json; charset=utf-8");
            res.keep_alive(false);
            std::string path(req.target());

            if (req.method() == http::verb::post &&
                (req[http::field::content_type] != "application/json" ||
                 req["X-Service-Bus-Console"] != "1" || req.body().size() > 4096)) {
                res.result(http::status::forbidden);
                res.body() = "{\"error\":\"invalid request\"}";
                res.prepare_payload();
                http::write(stream, res);
                return;
            }

            if (path == "/subscribe" && req.method() == http::verb::post) {
                Json::Value body;
                if (!parseJson(req.body(), body) || !body["topic"].isString()) {
                    res.result(http::status::bad_request);
                    res.body() = "{\"success\":false,\"error\":\"invalid body\"}";
                } else {
                    std::string topic = body["topic"].asString();
                    auto conn = client_->connection();
                    bool success = conn && topic_mgr_->topicSubscribe(conn, topic,
                        [topic](const std::string&, const std::string& msg) {
                            std::lock_guard<std::mutex> lock(g_msg_mutex);
                            g_messages.push_front({++g_next_msg_id, topic, msg, getCurrentTimestamp()});
                            if (g_messages.size() > 200) g_messages.pop_back();
                            g_received_count++;
                        }, name_);
                    if (success) {
                        std::lock_guard<std::mutex> lock(g_subscriptions_mutex);
                        g_subscriptions.insert(topic);
                    }
                    Json::Value result(Json::objectValue);
                    result["success"] = success;
                    result["topic"] = topic;
                    if (!success) result["error"] = "订阅失败：主题不存在或连接已断开";
                    res.body() = toJson(result);
                }
            } else if (path == "/unsubscribe" && req.method() == http::verb::post) {
                Json::Value body;
                if (!parseJson(req.body(), body) || !body["topic"].isString()) {
                    res.result(http::status::bad_request);
                    res.body() = "{\"success\":false,\"error\":\"invalid body\"}";
                } else {
                    std::string topic = body["topic"].asString();
                    auto conn = client_->connection();
                    bool ok = conn && topic_mgr_->topicCancel(conn, topic, name_);
                    {
                        std::lock_guard<std::mutex> lock(g_subscriptions_mutex);
                        g_subscriptions.erase(topic);
                    }
                    Json::Value result(Json::objectValue);
                    result["success"] = ok;
                    result["topic"] = topic;
                    if (!ok) result["error"] = "取消订阅失败或连接已断开";
                    res.body() = toJson(result);
                }
            } else if (path == "/clear-messages" && req.method() == http::verb::post) {
                {
                    std::lock_guard<std::mutex> lock(g_msg_mutex);
                    g_messages.clear();
                }
                res.body() = "{\"success\":true}";
            } else if (path == "/messages" && req.method() == http::verb::get) {
                Json::Value result(Json::arrayValue);
                std::lock_guard<std::mutex> lock(g_msg_mutex);
                for (const auto& msg : g_messages) {
                    Json::Value item(Json::objectValue);
                    item["id"] = Json::UInt64(msg.id);
                    item["topic"] = msg.topic;
                    item["message"] = msg.message;
                    item["time"] = msg.time;
                    result.append(item);
                }
                res.body() = toJson(result);
            } else if (path == "/status" && req.method() == http::verb::get) {
                Json::Value result(Json::objectValue);
                result["connected"] = client_->connected();
                result["received"] = g_received_count.load();
                result["name"] = name_;
                res.body() = toJson(result);
            } else if (path == "/subscriptions" && req.method() == http::verb::get) {
                Json::Value result(Json::arrayValue);
                std::lock_guard<std::mutex> lock(g_subscriptions_mutex);
                for (const auto& topic : g_subscriptions) result.append(topic);
                res.body() = toJson(result);
            } else if (path == "/create-topic" && req.method() == http::verb::post) {
                Json::Value body;
                if (!parseJson(req.body(), body) || !body["topic"].isString()) {
                    res.result(http::status::bad_request);
                    res.body() = "{\"success\":false,\"error\":\"invalid body\"}";
                } else {
                    std::string topic = body["topic"].asString();
                    auto conn = client_->connection();
                    bool success = conn && topic_mgr_->topicCreate(conn, topic, name_);
                    Json::Value result(Json::objectValue);
                    result["success"] = success;
                    result["topic"] = topic;
                    if (!success) result["error"] = "创建主题失败";
                    res.body() = toJson(result);
                }
            } else if (path == "/publish" && req.method() == http::verb::post) {
                Json::Value body;
                if (!parseJson(req.body(), body) || !body["topic"].isString() || !body["message"].isString()) {
                    res.result(http::status::bad_request);
                    res.body() = "{\"success\":false,\"error\":\"invalid body\"}";
                } else {
                    std::string topic = body["topic"].asString();
                    std::string message = body["message"].asString();
                    bool no_local = body.get("no_local", false).asBool();
                    auto conn = client_->connection();
                    bool success = conn && topic_mgr_->topicPublish(conn, topic, message, name_, no_local);
                    Json::Value result(Json::objectValue);
                    result["success"] = success;
                    result["topic"] = topic;
                    if (!success) result["error"] = "发布消息失败：主题不存在或连接断开";
                    res.body() = toJson(result);
                }
            } else if (path == "/delete-topic" && req.method() == http::verb::post) {
                Json::Value body;
                if (!parseJson(req.body(), body) || !body["topic"].isString()) {
                    res.result(http::status::bad_request);
                    res.body() = "{\"success\":false,\"error\":\"invalid body\"}";
                } else {
                    std::string topic = body["topic"].asString();
                    auto conn = client_->connection();
                    bool success = conn && topic_mgr_->topicRemove(conn, topic, name_);
                    if (success) {
                        std::lock_guard<std::mutex> lock(g_subscriptions_mutex);
                        g_subscriptions.erase(topic);
                    }
                    Json::Value result(Json::objectValue);
                    result["success"] = success;
                    result["topic"] = topic;
                    if (!success) result["error"] = "删除主题失败";
                    res.body() = toJson(result);
                }
            } else {
                res.result(http::status::not_found);
                res.body() = "{\"error\":\"Not found\"}";
            }
            res.prepare_payload();
            http::write(stream, res);
        } catch (const std::exception&) {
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

    auto requestor = std::make_shared<myrpc::client::Requestor>();
    auto topic_mgr = std::make_shared<myrpc::client::TopicManager>(requestor);
    auto dispatcher = std::make_shared<myrpc::Dispatcher>();

    auto rsp_cb = std::bind(&myrpc::client::Requestor::onResponse, requestor.get(),
                            std::placeholders::_1, std::placeholders::_2);
    dispatcher->registerHandler<myrpc::BaseMessage>(myrpc::MsgType::RSP_TOPIC, rsp_cb);

    auto pub_cb = std::bind(&myrpc::client::TopicManager::onPublish, topic_mgr.get(),
                            std::placeholders::_1, std::placeholders::_2);
    dispatcher->registerHandler<myrpc::TopicRequest>(myrpc::MsgType::REQ_TOPIC, pub_cb);

    auto client = myrpc::ClientFactory::create<myrpc::MuduoClient>("127.0.0.1", topic_port);
    auto msg_cb = std::bind(&myrpc::Dispatcher::onMessage, dispatcher.get(),
                           std::placeholders::_1, std::placeholders::_2);
    client->setMessageCallBack(msg_cb);
    client->connect();
    if (!client->connected()) {
        std::cerr << "无法连接到主题服务 127.0.0.1:" << topic_port << "\n";
        return 1;
    }

    std::cout << "订阅客户端 [" << name << "] 已启动 (主题服务 127.0.0.1:" << topic_port
              << ", 控制端口 " << control_port << ")" << std::endl;

    ControlServer server(topic_mgr, client, control_port, name);
    server.run();
    return 0;
}
