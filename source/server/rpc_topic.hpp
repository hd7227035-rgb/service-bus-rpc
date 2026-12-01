#pragma once
// 原有主题 TCP 协议的服务端管理器：维护进程内主题、订阅连接并推送消息。
// 存储接口记录主题活动，但不能替代进程内状态恢复；详见 GRADUATION_DEFENSE_GUIDE.md §5–7。

#include "../common/net.hpp"
#include "../common/message.hpp"
#include "../database/service_store.hpp"
#include <chrono>
#include <deque>
#include <iomanip>
#include <sstream>
#include <unordered_set>

namespace myrpc {
    namespace server {
        struct TopicLiveInfo {
            std::string topic;
            size_t subscribers = 0;
            uint64_t messages = 0;
            std::string last_published;
        };

        struct TopicEventInfo {
            uint64_t id = 0;
            std::string topic;
            std::string type;
            std::string data;
            std::string created_at;
        };

        struct TopicMessageInfo {
            uint64_t id = 0;
            std::string topic;
            std::string message;
            std::string publisher;
            std::string published_at;
        };

        // 服务端的主题管理
        class TopicManager {
        public:
            using ptr = std::shared_ptr<TopicManager>;
            TopicManager(std::shared_ptr<database::ServiceStore> store = nullptr)
                : _store(std::move(store)) {}
        private:
            // 订阅者类
            struct Subscriber {
                using ptr = std::shared_ptr<Subscriber>;
                Subscriber(const BaseConnection::ptr &conn) :_conn(conn) {}
                // 订阅者增加新的订阅主题
                void addTopic(const std::string &topic_name){
                    std::unique_lock<std::mutex> lock(_mutex);
                    _topic_names.insert(topic_name);
                }
                // 订阅者删除订阅主题
                void removeTopic(const std::string &topic_name){
                    std::unique_lock<std::mutex> lock(_mutex);
                    _topic_names.erase(topic_name);
                }

                std::mutex _mutex;
                BaseConnection::ptr _conn;                                   // 订阅者对应的连接
                std::unordered_set<std::string> _topic_names;                // 订阅的所有主题名称
            };
            // 主题类
            struct Topic {
                using ptr = std::shared_ptr<Topic>;
                Topic(const std::string &name):_topic_name(name) {}
                // 主题增加新的订阅者
                void addSubscriber(const Subscriber::ptr &subscriber){
                    std::unique_lock<std::mutex> lock(_mutex);
                    _subscriber_obj.insert(subscriber);
                }
                // 主题删除订阅者
                void removeSubscriber(const Subscriber::ptr &subscriber){
                    std::unique_lock<std::mutex> lock(_mutex);
                    _subscriber_obj.erase(subscriber);
                }
                size_t subscriberCount(){
                    std::unique_lock<std::mutex> lock(_mutex);
                    return _subscriber_obj.size();
                }
                std::unordered_set<Subscriber::ptr> snapshotSubscribers(){
                    std::unique_lock<std::mutex> lock(_mutex);
                    return _subscriber_obj;
                }
                // 主题发布订阅消息（可选 exclude_conn 用于 No Local 屏蔽发送连接自身回环）
                void pushMessage(const BaseMessage::ptr &msg, const std::string &now_str = "",
                                 const BaseConnection::ptr &exclude_conn = nullptr){
                    std::unique_lock<std::mutex> lock(_mutex);
                    ++_message_count;
                    if (!now_str.empty()) _last_published = now_str;
                    for(auto &subscriber_conn : _subscriber_obj){
                        if (exclude_conn && subscriber_conn->_conn == exclude_conn) continue;
                        subscriber_conn->_conn->send(msg);
                    }
                }

                std::mutex _mutex;
                std::string _topic_name;                                      // 主题名称
                uint64_t _message_count = 0;
                std::string _last_published;
                std::unordered_set<Subscriber::ptr> _subscriber_obj;        // 订阅该主题的所有订阅者对象
            };

        public:
            // 主题请求的回调处理——注册到Dispatcher消息分发器中
            void onTopicRequest(const BaseConnection::ptr &conn, TopicRequest::ptr &top_req){
                TopicOpType optype = top_req->getTopicOpType();
                std::string topic_name = top_req->getTopicKey();
                server_logger->INFO("收到主题操作请求: %d, 主题: '%s'", static_cast<int>(optype), topic_name.c_str());
                bool ret = true;
                switch (optype){
                    case TopicOpType::TOPIC_CREATE:
                        topicCreate(conn, top_req);
                        break;
                    case TopicOpType::TOPIC_REMOVE:
                        topicRemove(conn, top_req);
                        break;
                    case TopicOpType::TOPIC_SUBSCRIBE:
                        ret = topicSubscrible(conn, top_req);
                        break;
                    case TopicOpType::TOPIC_CANCEL:
                        topicCancel(conn, top_req);
                        break;
                    case TopicOpType::TOPIC_PUBLISH:
                        ret = topicPublish(conn, top_req);
                        break;
                    default:
                        // 主题操作不存在
                        server_logger->ERROR("收到无效的主题操作类型: %d", static_cast<int>(optype));
                        return errorResponse(conn, top_req, RCode::RCODE_INVALID_OPTYPE);
                }
                // 结果出错 只有主题不存在一种错误
                if (ret == false){
                    return errorResponse(conn, top_req, RCode::RCODE_NOT_FOUND_TOPIC);
                }
                return topicResponse(conn, top_req, RCode::RCODE_OK);
            }
            // 连接关闭的回调处理——注册到Dispatcher消息分发器中
            void onConnshutdown(const BaseConnection::ptr &conn){
                std::vector<Topic::ptr> topics;
                Subscriber::ptr subscribe;
                // 1.根据连接查找是否是订阅者关联的连接关闭
                //   不是订阅者关联的连接关闭直接返回 是先获取订阅者对象
                //   是先获取订阅者对象 然后依次获取订阅的所有主题对象并删除连接和订阅者的映射关系
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto sub_it = _subscribers.find(conn);
                    if (sub_it == _subscribers.end()){
                        // 不是订阅者关联的连接关闭 直接返回
                        server_logger->DEBUG("一个非订阅者连接关闭");
                        return;
                    }
                    subscribe = sub_it->second;
                    server_logger->INFO("订阅者连接关闭, 涉及 %zu 个主题", subscribe->_topic_names.size());
                    for(auto &topic_name : subscribe->_topic_names){
                        auto topic_it = _topics.find(topic_name);
                        if (topic_it == _topics.end()){
                            continue;
                        }
                        topics.push_back(topic_it->second);
                        if (_store) _store->recordSubscription(topic_name, subscriberId(conn), false);
                    }
                    _subscribers.erase(sub_it);
                }
                // 2.依次遍历所有的主题对象 删除连接关闭的订阅者对象
                for(auto &topic : topics){
                    topic->removeSubscriber(subscribe);
                }
                if (subscribe) {
                    for (const auto &topic_name : subscribe->_topic_names) {
                        appendEvent(topic_name, "unsubscribed", subscriberId(conn));
                    }
                }
            }

            std::vector<TopicLiveInfo> liveSnapshot() {
                std::vector<std::pair<std::string, Topic::ptr>> copy;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    for (const auto &entry : _topics) copy.emplace_back(entry.first, entry.second);
                }
                std::vector<TopicLiveInfo> result;
                result.reserve(copy.size());
                for (const auto &entry : copy) {
                    TopicLiveInfo info;
                    info.topic = entry.first;
                    info.subscribers = entry.second->subscriberCount();
                    {
                        std::unique_lock<std::mutex> tlock(entry.second->_mutex);
                        info.messages = entry.second->_message_count;
                        info.last_published = entry.second->_last_published;
                    }
                    result.push_back(std::move(info));
                }
                return result;
            }

            std::vector<TopicEventInfo> recentEvents(size_t limit = 100) {
                std::unique_lock<std::mutex> lock(_history_mutex);
                std::vector<TopicEventInfo> result;
                size_t count = std::min(limit, _recent_events.size());
                result.reserve(count);
                for (size_t i = 0; i < count; ++i) result.push_back(_recent_events[i]);
                return result;
            }

            std::vector<TopicMessageInfo> recentMessages(const std::string &topic_name = "", size_t limit = 100) {
                std::unique_lock<std::mutex> lock(_history_mutex);
                std::vector<TopicMessageInfo> result;
                for (const auto &item : _recent_messages) {
                    if (!topic_name.empty() && item.topic != topic_name) continue;
                    result.push_back(item);
                    if (result.size() >= limit) break;
                }
                return result;
            }

            size_t connectedSubscribers() {
                std::unique_lock<std::mutex> lock(_mutex);
                return _subscribers.size();
            }

        private:
            static std::string nowTimestamp() {
                auto now = std::chrono::system_clock::now();
                auto tt = std::chrono::system_clock::to_time_t(now);
                std::tm tm_buf{};
                localtime_r(&tt, &tm_buf);
                std::ostringstream ss;
                ss << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S");
                return ss.str();
            }
            void appendEvent(const std::string &topic, const std::string &type, const std::string &data = "") {
                std::unique_lock<std::mutex> lock(_history_mutex);
                TopicEventInfo ev;
                ev.id = ++_next_event_id;
                ev.topic = topic;
                ev.type = type;
                ev.data = data;
                ev.created_at = nowTimestamp();
                _recent_events.push_front(std::move(ev));
                if (_recent_events.size() > 200) _recent_events.pop_back();
            }
            void appendMessage(const std::string &topic, const std::string &message, const std::string &publisher, const std::string &ts) {
                std::unique_lock<std::mutex> lock(_history_mutex);
                TopicMessageInfo msg;
                msg.id = ++_next_msg_id;
                msg.topic = topic;
                msg.message = message;
                msg.publisher = publisher;
                msg.published_at = ts;
                _recent_messages.push_front(std::move(msg));
                if (_recent_messages.size() > 200) _recent_messages.pop_back();
            }
            // 同一连接在订阅和取消订阅时使用同一标识；不同客户端不共用数据库计数。
            static std::string subscriberId(const BaseConnection::ptr &conn) {
                return "connection-" + std::to_string(reinterpret_cast<std::uintptr_t>(conn.get()));
            }
            // 主题创建
            void topicCreate(const BaseConnection::ptr &conn, const TopicRequest::ptr &top_req){
                std::string topic_name = top_req->getTopicKey();
                bool created = false;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    if (_topics.find(topic_name) == _topics.end()) {
                        server_logger->DEBUG("创建主题: '%s'", topic_name.c_str());
                        auto topic = std::make_shared<Topic>(topic_name);
                        _topics.insert(std::make_pair(topic_name, topic));
                        created = true;
                    }
                }
                if (created) {
                    const std::string actor = top_req->getActor().empty() ? "TopicServer 控制台" : top_req->getActor();
                    if (_store) _store->createTopic(topic_name);
                    appendEvent(topic_name, "created", actor);
                }
            }
            // 主题删除
            void topicRemove(const BaseConnection::ptr &conn, const TopicRequest::ptr &top_req){
                // 1.根据主题先找到主题对象 然后获取该主题所有关联的订阅者连接
                std::string topic_name = top_req->getTopicKey();
                Topic::ptr topic;
                std::unordered_set<Subscriber::ptr> subscribers;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto it_top = _topics.find(topic_name);
                    if (it_top == _topics.end()){
                        server_logger->ERROR("主题删除失败: 主题 '%s' 不存在", topic_name.c_str());
                        return;
                    }
                    topic = it_top->second;
                    subscribers = topic->snapshotSubscribers();
                    _topics.erase(it_top);
                }
                const std::string actor = top_req->getActor().empty() ? "TopicServer 控制台" : top_req->getActor();
                if (_store) _store->removeTopic(topic_name);
                appendEvent(topic_name, "deleted", actor);
                // 2.依次遍历获取到的订阅者对象 删除主题
                for (auto &subscriber : subscribers){
                    subscriber->removeTopic(topic_name);
                }
            }
            // 主题订阅
            bool topicSubscrible(const BaseConnection::ptr &conn, const TopicRequest::ptr &top_req){
                // 1.根据订阅的主题先找到主题对象 以及订阅者对象
                std::string topic_name = top_req->getTopicKey();
                Topic::ptr topic;
                Subscriber::ptr subscriber;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto topic_it = _topics.find(topic_name);
                    if (topic_it == _topics.end()){
                        server_logger->ERROR("订阅失败: 主题 '%s' 不存在", topic_name.c_str());
                        return false;
                    }
                    topic = topic_it->second;
                    auto sub_it = _subscribers.find(conn);
                    if (sub_it == _subscribers.end()){
                        subscriber = std::make_shared<Subscriber>(conn);
                        _subscribers.insert(std::make_pair(conn, subscriber));
                    }
                    else{
                        subscriber = sub_it->second;
                    }
                }
                // 2.在主题对象中新增一个订阅者对象关联的连接 在订阅者对象中新增订阅主题
                topic->addSubscriber(subscriber);
                subscriber->addTopic(topic_name);
                const std::string sub_label = top_req->getActor().empty() ? subscriberId(conn) : top_req->getActor();
                if (_store) _store->recordSubscription(topic_name, sub_label, true);
                appendEvent(topic_name, "subscribed", sub_label);
                return true;
            }
            // 主题取消订阅
            void topicCancel(const BaseConnection::ptr &conn, const TopicRequest::ptr &top_req){
                // 1.根据订阅的主题找到主题对象 以及订阅者对象
                std::string topic_name = top_req->getTopicKey();
                Topic::ptr topic;
                Subscriber::ptr subscriber;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto topic_it = _topics.find(topic_name);
                    if (topic_it != _topics.end()){
                        topic = topic_it->second;
                    }
                    auto sub_it = _subscribers.find(conn);
                    if (sub_it != _subscribers.end()){
                        subscriber = sub_it->second;
                    }
                }
                // 从主题对象中删除订阅者关联的连接 从订阅者对象中删除所订阅的主题名称
                if (topic && subscriber){
                    topic->removeSubscriber(subscriber);
                }
                if (subscriber){
                    subscriber->removeTopic(topic_name);
                    const std::string sub_label = top_req->getActor().empty() ? subscriberId(conn) : top_req->getActor();
                    if (_store) _store->recordSubscription(topic_name, sub_label, false);
                    appendEvent(topic_name, "unsubscribed", sub_label);
                }
            }
            // 主题发布
            bool topicPublish(const BaseConnection::ptr &conn, const TopicRequest::ptr &top_req){
                Topic::ptr topic;
                std::string topic_name = top_req->getTopicKey();
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto topic_it = _topics.find(topic_name);
                    if (topic_it == _topics.end()){
                        server_logger->ERROR("发布失败: 主题 '%s' 不存在", topic_name.c_str());
                        return false;
                    }
                    topic = topic_it->second;
                }
                const std::string ts = nowTimestamp();
                const std::string pub_label = top_req->getActor().empty() ? "TopicServer 控制台" : top_req->getActor();
                topic->pushMessage(top_req, ts, top_req->getNoLocal() ? conn : nullptr);
                if (_store) _store->recordTopicMessage(topic_name, top_req->getTopicMsg(), pub_label);
                appendMessage(topic_name, top_req->getTopicMsg(), pub_label, ts);
                appendEvent(topic_name, "published", pub_label + ": " + top_req->getTopicMsg().substr(0, 64));
                return true;
            }

            // 主题操作正确响应发送
            void topicResponse(const BaseConnection::ptr &conn, const TopicRequest::ptr &top_req, RCode rcode){
                auto top_rsp = MessageFactory::create<TopicResponse>();
                top_rsp->setMsgId(top_req->getMsgId());
                top_rsp->setMsgType(MsgType::RSP_TOPIC);
                top_rsp->setRCode(rcode);
                conn->send(top_rsp);
            }
            // 主题操作错误响应发送
            void errorResponse(const BaseConnection::ptr &conn, const TopicRequest::ptr &top_req, RCode rcode){
                auto top_rsp = MessageFactory::create<TopicResponse>();
                top_rsp->setMsgId(top_req->getMsgId());
                top_rsp->setMsgType(MsgType::RSP_TOPIC);
                top_rsp->setRCode(rcode);
                conn->send(top_rsp);
            }

        private:
            std::mutex _mutex;
            std::unordered_map<std::string, Topic::ptr> _topics;                     // 主题对象的集合
            std::unordered_map<BaseConnection::ptr, Subscriber::ptr> _subscribers;   // 订阅者对象的集合
            std::shared_ptr<database::ServiceStore> _store;                          // 持久化存储
            std::mutex _history_mutex;
            std::deque<TopicEventInfo> _recent_events;
            std::deque<TopicMessageInfo> _recent_messages;
            uint64_t _next_event_id = 0;
            uint64_t _next_msg_id = 0;
        };
    }
}