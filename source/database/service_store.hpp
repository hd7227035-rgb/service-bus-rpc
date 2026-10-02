#pragma once
#include "../common/message.hpp"
#include <chrono>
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
};

// 无外部依赖的测试替身；不跨进程持久化。
class MemoryServiceStore : public ServiceStore {
public:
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
};
} // namespace myrpc::database
