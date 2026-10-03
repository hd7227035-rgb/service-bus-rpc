#pragma once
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
