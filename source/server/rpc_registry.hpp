#pragma once
// ProviderManager/PDManager 管理当前进程活连接、注册发现与上线/下线通知。
// HealthMap 记录最近心跳与超时/离线状态；数据库历史不等于在线发现，见 GRADUATION_DEFENSE_GUIDE.md §6–7。

#include "rpc_router.hpp"
#include "../database/service_store.hpp"
#include "../database/method_schema.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <chrono>

namespace myrpc {
    namespace server {
        static constexpr int HealthHealthy = 0;
        static constexpr int HealthTimeout = 1;
        static constexpr int HealthOffline = 2;
        using HealthRecord = std::pair<std::chrono::steady_clock::time_point, int>;
        using HealthMap = std::map<std::string, std::map<Address, HealthRecord>>;
        class ProviderManager {
        public:
            using ptr = std::shared_ptr<ProviderManager>;
            // 服务提供者结构体
            struct Provider {
                using ptr = std::shared_ptr<Provider>;
                std::mutex _mutex;
                BaseConnection::ptr _conn;          // 维护的连接
                Address _host;                      // 主机信息
                std::vector<std::string> _methods;  // 提供的所有服务
                std::chrono::steady_clock::time_point last_seen = std::chrono::steady_clock::now();

                Provider(const BaseConnection::ptr &conn, const Address &host)
                :_conn(conn), _host(host) {}
                void addMethod(const std::string &method){
                    std::unique_lock<std::mutex> lock(_mutex);
                    _methods.emplace_back(method);
                }
            };

            // 返回 true 表示该方法/地址首次上线；同连接重复注册不重复通知。
            bool addProvider(const BaseConnection::ptr &conn, const Address &host, const std::string &method){
                std::unique_lock<std::mutex> lock(_mutex);
                auto it = _conn_provider.find(conn);
                if (it == _conn_provider.end()) {
                    it = _conn_provider.emplace(conn, std::make_shared<Provider>(conn, host)).first;
                } else if (it->second->_host != host) {
                    return false; // 同一连接不允许用不同地址覆盖注册身份
                }
                auto &methods = it->second->_methods;
                it->second->last_seen = std::chrono::steady_clock::now();
                if (std::find(methods.begin(), methods.end(), method) != methods.end()) return false;
                methods.push_back(method);
                auto &providers = _method_providers[method];
                bool first = std::none_of(providers.begin(), providers.end(), [&](const Provider::ptr &p) {
                    return p->_host == host;
                });
                providers.insert(it->second);
                _health_history[method][host] = HealthRecord(it->second->last_seen, HealthHealthy);

                return first;
            }
            // 当一个服务提供者断开连接后 需要获取它的相关信息——用于服务下线通知
            Provider::ptr getProvider(const BaseConnection::ptr &conn){
                std::unique_lock<std::mutex> lock(_mutex);
                auto it = _conn_provider.find(conn);
                if (it != _conn_provider.end()){
                    return it->second;
                }
                return Provider::ptr();
            }
            // 返回该连接离开后真正离线的方法；通知与持久化在锁外进行。
            std::vector<std::string> delProvider(const BaseConnection::ptr &conn, int state = HealthOffline){
                std::unique_lock<std::mutex> lock(_mutex);
                auto it = _conn_provider.find(conn);
                if (it == _conn_provider.end()) return {};
                auto provider = it->second;
                std::vector<std::string> offline;
                for (const auto &method : provider->_methods){
                    auto &providers = _method_providers[method];
                    providers.erase(provider);
                    if (std::none_of(providers.begin(), providers.end(), [&](const Provider::ptr &p) {
                        return p->_host == provider->_host;
                    })) offline.push_back(method);
                    _health_history[method][provider->_host] = HealthRecord(provider->last_seen, state);
                    if (providers.empty()) _method_providers.erase(method);
                }
                _conn_provider.erase(it);
                return offline;
            }
            bool heartbeat(const BaseConnection::ptr &conn, const Address &host, const std::string &method){
                std::lock_guard<std::mutex> lock(_mutex);
                auto it = _conn_provider.find(conn);
                if (it == _conn_provider.end() || it->second->_host != host) return false;
                auto &methods = it->second->_methods;
                if (std::find(methods.begin(), methods.end(), method) == methods.end()) return false;
                it->second->last_seen = std::chrono::steady_clock::now();
                return true;
            }
            std::vector<BaseConnection::ptr> expired(std::chrono::steady_clock::duration timeout){
                std::lock_guard<std::mutex> lock(_mutex);
                std::vector<BaseConnection::ptr> result;
                auto now = std::chrono::steady_clock::now();
                for (const auto &entry : _conn_provider) {
                    if (now - entry.second->last_seen >= timeout) result.push_back(entry.first);
                }
                return result;
            }

            // 获取所有能够提供目标服务的主机信息
            std::vector<Address> methodHosts(const std::string &method){
                std::unique_lock<std::mutex> lock(_mutex);
                auto it = _method_providers.find(method);
                if (it == _method_providers.end()){
                    return std::vector<Address>();
                }
                // 遍历集合中的所有服务提供者 获取地址信息
                std::set<Address> unique;
                for(auto &provider : it->second){
                    unique.insert(provider->_host);
                }
                return {unique.begin(), unique.end()};
            }
            // 活连接快照：只取内存中可用于服务发现的提供者，不查询历史数据库。
            std::map<std::string, std::set<Address>> liveSnapshot() {
                std::lock_guard<std::mutex> lock(_mutex);
                std::map<std::string, std::set<Address>> result;
                for (const auto &entry : _method_providers) {
                    for (const auto &provider : entry.second) result[entry.first].insert(provider->_host);
                }
                return result;
            }
            HealthMap healthSnapshot() {
                std::lock_guard<std::mutex> lock(_mutex);
                auto result = _health_history;
                for (const auto &entry : _method_providers) {
                    for (const auto &provider : entry.second)
                        result[entry.first][provider->_host] = HealthRecord(provider->last_seen, HealthHealthy);
                }
                return result;
            }



        private:
            std::mutex _mutex;
            // 建立服务与提供者之间的映射关系 用来表示一个服务都有哪些服务提供者 一对多的关系
            std::unordered_map<std::string, std::set<Provider::ptr>> _method_providers;
            // 建立连接与提供者之间的映射关系 用来表示一个连接对应了哪个服务提供者 一对一的关系
            std::unordered_map<BaseConnection::ptr, Provider::ptr> _conn_provider;
            HealthMap _health_history;
        };

        class DiscovererManager {
        public:
            using ptr = std::shared_ptr<DiscovererManager>;
            // 服务发现者结构体
            struct Discoverer {
                using ptr = std::shared_ptr<Discoverer>;
                std::mutex _mutex;
                BaseConnection::ptr _conn;            // 维护的连接
                std::vector<std::string> _methods;    // 发现的所有服务

                Discoverer(const BaseConnection::ptr &conn)
                :_conn(conn)
                {}
                void addMethod(const std::string &method){
                    std::unique_lock<std::mutex> lock(_mutex);
                    _methods.emplace_back(method);
                }
            };

            // 当每次客户端进行服务发现时新增服务发现者
            Discoverer::ptr addDiscoverer(const BaseConnection::ptr &conn, const std::string &method){
                Discoverer::ptr discoverer;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto it = _conn_discoverer.find(conn);
                    if (it != _conn_discoverer.end()){
                        discoverer = it->second;
                    }
                    else{
                        discoverer = std::make_shared<Discoverer>(conn);
                        _conn_discoverer.insert(std::make_pair(conn, discoverer));
                    }
                    auto &discoverers = _method_discoverers[method];
                    discoverers.insert(discoverer);
                }
                discoverer->addMethod(method);
                return discoverer;
            }
            // 当服务发现者断开连接时从集合中删除
            void delDiscoverer(const BaseConnection::ptr &conn){
                std::unique_lock<std::mutex> lock(_mutex);
                auto it = _conn_discoverer.find(conn);
                if (it == _conn_discoverer.end()){
                    return;
                }
                Discoverer::ptr discoverer = it->second;
                for(auto &method : discoverer->_methods){
                    auto &discoverers = _method_discoverers[method];
                    discoverers.erase(discoverer);
                }
                _conn_discoverer.erase(it);
            }
            // 当有新的服务提供者上线服务时 通知之前所有发现过该服务的发现者 哪个主机也可以提供服务了
            void onlineNotify(const std::string &method, const Address &host){
                return notify(method, host, ServiceOpType::SERVICE_ONLINE);
            }
            // 当有服务提供者下线时 通知之前所有发现过该服务的发现者 哪个主机不能提供服务了
            void offlineNotify(const std::string &method, const Address &host){
                return notify(method, host, ServiceOpType::SERVICE_OFFLINE);
            }

        private:
            void notify(const std::string &method, const Address &host, const ServiceOpType &optype){
                std::unique_lock<std::mutex> lock(_mutex);
                auto it=_method_discoverers.find(method);
                if (it == _method_discoverers.end()){
                    return;
                }
                // 构建服务上线或下线请求并发送
                auto svr_req = MessageFactory::create<ServiceRequest>();
                svr_req->setMethod(method);
                svr_req->setHost(host);
                svr_req->setMsgId(UuId::uuId());
                svr_req->setMsgType(MsgType::REQ_SERVICE);
                svr_req->setServiceOptype(optype);
                for (auto &discoverer : it->second){
                    discoverer->_conn->send(svr_req);
                }
            }

        private:
            std::mutex _mutex;
            // 建立服务于发现者之间的映射关系 用来表示一个服务都被哪些发现者发现过 一对多的关系
            std::unordered_map<std::string, std::set<Discoverer::ptr>> _method_discoverers;
            // 建立连接于发现者之间的映射关系 用来表示一个连接对应了哪个服务发现者 一对一的关系
            std::unordered_map<BaseConnection::ptr, Discoverer::ptr> _conn_discoverer;
        };

        class PDManager {
        public:
            using ptr = std::shared_ptr<PDManager>;
            explicit PDManager(std::shared_ptr<database::ServiceStore> store = nullptr)
            :_providers(std::make_shared<ProviderManager>()),
            _discoverers(std::make_shared<DiscovererManager>()), _store(std::move(store))
            {}
            std::map<std::string, std::set<Address>> liveSnapshot() {
                std::lock_guard<std::recursive_mutex> lock(_operation_mutex);
                return _providers->liveSnapshot();
            }


            HealthMap healthSnapshot() {
                std::lock_guard<std::recursive_mutex> lock(_operation_mutex);
                return _providers->healthSnapshot();
            }

            // 服务操作请求 注册与发现的回调处理——注册到Dispatcher事件分发器中
            void onServiceRequest(const BaseConnection::ptr &conn, ServiceRequest::ptr &svr_req){
                ServiceOpType optype = svr_req->getServiceOpType();

                std::lock_guard<std::recursive_mutex> lock(_operation_mutex);
                // 1.服务注册——a.新增服务提供者 b.服务上线通知 c.发送响应
                if (optype == ServiceOpType::SERVICE_REGISTRY){
                    auto host = svr_req->getHost();
                    auto method = svr_req->getMethod();
                    auto schema = svr_req->getSchema();
                    bool valid = !method.empty() && method.size() <= 128 &&
                        host.second > 0 && host.second <= 65535 &&
                        (schema.isNull() || database::validSchema(schema));
                    if (valid) {
                        auto it = _schemas.find(method);
                        if (it != _schemas.end() && !it->second.isNull() && it->second != schema)
                            valid = false;
                    }
                    if (valid && _store) {
                        try { valid = _store->registerSchema(method, schema); }
                        catch (const std::exception &e) {
                            server_logger->ERROR("注册元数据存储失败: %s", e.what());
                            valid = false;
                        }
                    }
                    if (!valid) return registerResponse(conn, svr_req, RCode::RCODE_INVALID_PARAMS);
                    if (!schema.isNull()) _schemas[method] = schema;
                    server_logger->INFO("服务注册: '%s' -> %s:%d",
                        svr_req->getMethod().c_str(), host.first.c_str(), host.second);
                    bool first = _providers->addProvider(conn, host, svr_req->getMethod());
                    if (first) {
                        if (_store) {
                            try { _store->markOnline(svr_req->getMethod(), host); }
                            catch (const std::exception &e) { server_logger->ERROR("服务持久化失败: %s", e.what()); }
                        }
                        _discoverers->onlineNotify(svr_req->getMethod(), host);
                    }
                    return registerResponse(conn, svr_req);
                }

                // 2.服务发现——a.新增服务发现者 b.发送响应
                else if (optype == ServiceOpType::SERVICE_DISCOVERY){
                    server_logger->INFO("服务发现请求: '%s'", svr_req->getMethod().c_str());
                    _discoverers->addDiscoverer(conn, svr_req->getMethod());
                    return discoverResponse(conn, svr_req);
                }
                else if (optype == ServiceOpType::SERVICE_HEARTBEAT){
                    bool valid = _providers->heartbeat(conn, svr_req->getHost(), svr_req->getMethod());
                    auto rsp = MessageFactory::create<ServiceResponse>();
                    rsp->setMsgId(svr_req->getMsgId());
                    rsp->setMsgType(MsgType::RSP_SERVICE);
                    rsp->setServiceOptype(ServiceOpType::SERVICE_HEARTBEAT);
                    rsp->setRCode(valid ? RCode::RCODE_OK : RCode::RCODE_NOT_FOUND_SERVICE);
                    conn->send(rsp);
                    return;
                }
                // 3.未知服务操作
                else{
                    server_logger->ERROR("未知服务操作类型: %d", static_cast<int>(optype));
                    return errorResponse(conn, svr_req);
                }
            }
            // 定时调用；将超时提供者从发现集合移除后关闭连接。
            void checkExpired(std::chrono::steady_clock::duration timeout){
                std::lock_guard<std::recursive_mutex> lock(_operation_mutex);
                auto connections = _providers->expired(timeout);
                for (const auto &conn : connections) {
                    onConnshutdown(conn, HealthTimeout);
                    conn->shutdown();
                }
            }

            void onConnshutdown(const BaseConnection::ptr &conn, int healthState = HealthOffline){
                std::lock_guard<std::recursive_mutex> lock(_operation_mutex);
                auto provider = _providers->getProvider(conn);
                if (provider.get() != nullptr){
                    server_logger->INFO("服务提供者下线: %s:%d (提供 %zu 个服务)",
                        provider->_host.first.c_str(), provider->_host.second, provider->_methods.size());
                    auto offline = _providers->delProvider(conn, healthState);
                    for (const auto &method : offline){
                        if (_store) {
                            try { _store->markOffline(method, provider->_host); }
                            catch (const std::exception &e) { server_logger->ERROR("服务离线持久化失败: %s", e.what()); }
                        }
                        _discoverers->offlineNotify(method, provider->_host);
                    }
                }
                _discoverers->delDiscoverer(conn);
            }

        private:
            // 服务注册响应
            void registerResponse(const BaseConnection::ptr &conn, const ServiceRequest::ptr &svr_req,
                                  RCode code = RCode::RCODE_OK){
                auto svr_rsp=MessageFactory::create<ServiceResponse>();
                svr_rsp->setMsgId(svr_req->getMsgId());
                svr_rsp->setMsgType(MsgType::RSP_SERVICE);
                svr_rsp->setServiceOptype(ServiceOpType::SERVICE_REGISTRY);
                svr_rsp->setRCode(code);
                conn->send(svr_rsp);
            }
            // 服务发现响应
            void discoverResponse(const BaseConnection::ptr &conn, const ServiceRequest::ptr &svr_req){
                auto svr_rsp=MessageFactory::create<ServiceResponse>();
                svr_rsp->setMsgId(svr_req->getMsgId());
                svr_rsp->setMsgType(MsgType::RSP_SERVICE);
                svr_rsp->setServiceOptype(ServiceOpType::SERVICE_DISCOVERY);
                std::vector<Address> hosts = _providers->methodHosts(svr_req->getMethod());
                if (hosts.empty()){
                    server_logger->INFO("服务发现: '%s' - 未找到可用服务提供者", svr_req->getMethod().c_str());
                    svr_rsp->setRCode(RCode::RCODE_NOT_FOUND_SERVICE);
                    return conn->send(svr_rsp);
                }
                else{
                    server_logger->INFO("服务发现: '%s' - 找到 %zu 个服务提供者",
                        svr_req->getMethod().c_str(), hosts.size());
                    svr_rsp->setRCode(RCode::RCODE_OK);
                    svr_rsp->setMethod(svr_req->getMethod());
                    svr_rsp->setHosts(hosts);
                    return conn->send(svr_rsp);
                }
            }
            // 未知服务操作响应
            void errorResponse(const BaseConnection::ptr &conn, const ServiceRequest::ptr &svr_req){
                auto svr_rsp=MessageFactory::create<ServiceResponse>();
                svr_rsp->setMsgId(svr_req->getMsgId());
                svr_rsp->setMsgType(MsgType::RSP_SERVICE);
                svr_rsp->setServiceOptype(ServiceOpType::SERVICE_UNKNOW);
                svr_rsp->setRCode(RCode::RCODE_INVALID_OPTYPE);
                conn->send(svr_rsp);
            }

        private:
            ProviderManager::ptr _providers;
            DiscovererManager::ptr _discoverers;
            std::shared_ptr<database::ServiceStore> _store;
            std::map<std::string, Json::Value> _schemas;
            // 串行化注册、心跳、扫描、断线和通知，避免旧事件覆盖新状态。
            std::recursive_mutex _operation_mutex;
        };
    }
}