#pragma once
// ServiceStore 抽象 RPC 注册历史/元数据与主题记录；MemoryServiceStore 不跨进程持久化，
// 其主题方法沿用接口默认行为（不保存主题列表/事件）。在线发现仍以 ProviderManager 活连接为准。
// 当前两个进程的存储边界与限制见 CONSOLE_HANDOFF.md §3、§6–7。

#include "../common/message.hpp"
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace myrpc::database {
// 持久化的是注册历史；服务发现只读取 ProviderManager 中当前进程的活连接。
// 同一 endpoint 可以由多个连接注册：仅最后一个连接离开时才标记离线。
struct ServiceRecord {
    std::string method;
    Address host;
    bool online;
};

class ServiceStore {
public:
    virtual ~ServiceStore() = default;
    virtual void markOnline(const std::string& method, const Address& host) = 0;
    virtual void markOffline(const std::string& method, const Address& host) = 0;
    virtual std::vector<ServiceRecord> snapshot() const = 0;
    // 默认内存存储仍可用于旧测试；新功能由支持元数据的实现覆写。
    virtual bool registerSchema(const std::string&, const Json::Value&) { return true; }
    virtual Json::Value schema(const std::string&) const { return Json::Value(); }
    virtual void recordCall(const std::string&, const std::string&, const Address&,
                            bool, double, const std::string&) {}
    virtual Json::Value callHistory(unsigned int) const { return Json::Value(Json::arrayValue); }
    virtual Json::Value eventHistory(unsigned int) const { return Json::Value(Json::arrayValue); }

    // 主题持久化接口
    virtual bool createTopic(const std::string&) { return true; }
    virtual bool removeTopic(const std::string&) { return true; }
    virtual bool recordTopicMessage(const std::string&, const std::string&, const std::string&) { return true; }
    virtual bool recordSubscription(const std::string&, const std::string&, bool) { return true; }
    virtual bool recordTopicEvent(const std::string&, const std::string&, const std::string&) { return true; }
    virtual Json::Value topicSnapshot() const { return Json::Value(Json::arrayValue); }
    virtual Json::Value topicMessages(const std::string&, unsigned int) const { return Json::Value(Json::arrayValue); }
    virtual Json::Value topicEvents(unsigned int) const { return Json::Value(Json::arrayValue); }
};

// 无外部依赖的测试替身；不跨进程持久化。
class MemoryServiceStore : public ServiceStore {
public:
    bool registerSchema(const std::string& method, const Json::Value& fields) override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = schemas_.find(method);
        if (it != schemas_.end() && !it->second.isNull() && it->second != fields) return false;
        if (!fields.isNull()) schemas_[method] = fields;
        return true;
    }
    Json::Value schema(const std::string& method) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = schemas_.find(method);
        return it == schemas_.end() ? Json::Value() : it->second;
    }
    void markOnline(const std::string& method, const Address& host) override { update(method, host, true); }
    void markOffline(const std::string& method, const Address& host) override { update(method, host, false); }
    std::vector<ServiceRecord> snapshot() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return records_;
    }
private:
    void update(const std::string& method, const Address& host, bool online) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& record : records_) {
            if (record.method == method && record.host == host) {
                record.online = online;
                return;
            }
        }
        records_.push_back({method, host, online});
    }
    mutable std::mutex mutex_;
    std::vector<ServiceRecord> records_;
    std::map<std::string, Json::Value> schemas_;
};
} // namespace myrpc::database
