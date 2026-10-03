#pragma once
// Provider 发送注册请求，Discoverer 缓存方法的主机列表并按策略选址。
// LeastUsed 是本客户端累计分配次数，不是服务端实时负载；见 CONSOLE_HANDOFF.md §7。

#include "../common/message.hpp"
#include "../common/net.hpp"
#include "requestor.hpp"
#include <algorithm>
#include <random>

namespace myrpc {
    namespace client {
        // 第三种策略采用最少累计分配次数：无需服务端上报连接数或虚构权重。
        enum class RoutingStrategy { RoundRobin, Random, LeastUsed };

        class Provider {
        public:
            using ptr = std::shared_ptr<Provider>;
            Provider(const Requestor::ptr &requestor):_requestor(requestor){}

            bool registerMethod(const BaseConnection::ptr &conn, const std::string &method,
                                const Address &host, const Json::Value &schema = Json::Value()){
                auto svr_req = MessageFactory::create<ServiceRequest>();
                svr_req->setSchema(schema);
                svr_req->setMsgId(UuId::uuId());
                svr_req->setMsgType(MsgType::REQ_SERVICE);
                svr_req->setServiceOptype(ServiceOpType::SERVICE_REGISTRY);
                svr_req->setMethod(method);
                svr_req->setHost(host);
                BaseMessage::ptr msg;
                bool ret = _requestor->send(conn, svr_req, msg);
                if (ret == false){
                    client_logger->ERROR("服务 '%s' 注册请求发送失败!", method.c_str());
                    return false;
                }
                ServiceResponse::ptr svr_rsp = std::dynamic_pointer_cast<ServiceResponse>(msg);
                if (svr_rsp.get() == nullptr){
                    client_logger->ERROR("服务 '%s' 注册响应消息转换失败!", method.c_str());
                    return false;
                }
                if (svr_rsp->getRCode() != RCode::RCODE_OK){
                    client_logger->ERROR("服务 '%s' 注册失败! 原因: %s", method.c_str(), errReason(svr_rsp->getRCode()).c_str());
                    return false;
                }
                return true;
            }

        private:
            Requestor::ptr _requestor;
        };

        class MethodHost {
        public:
            using ptr = std::shared_ptr<MethodHost>;
            MethodHost(){}
            MethodHost(const std::vector<Address> &hosts):_hosts(hosts), _uses(hosts.size(), 0){}

            void addHost(const Address &host){
                std::unique_lock<std::mutex> lock(_mutex);
                if (std::find(_hosts.begin(), _hosts.end(), host) != _hosts.end()) return;
                _hosts.push_back(host);
                _uses.push_back(0);
            }
            void removeHost(const Address &host){
                std::unique_lock<std::mutex> lock(_mutex);
                for (size_t i = 0; i < _hosts.size(); ++i){
                    if (_hosts[i] == host){
                        _hosts.erase(_hosts.begin() + i);
                        _uses.erase(_uses.begin() + i);
                        break;
                    }
                }
            }
            Address chooseHost(RoutingStrategy strategy = RoutingStrategy::RoundRobin){
                std::unique_lock<std::mutex> lock(_mutex);
                if (_hosts.empty()) return {};
                size_t pos = 0;
                if (strategy == RoutingStrategy::RoundRobin) pos = _idx++ % _hosts.size();
                else if (strategy == RoutingStrategy::Random) {
                    thread_local std::mt19937 engine(std::random_device{}());
                    pos = std::uniform_int_distribution<size_t>(0, _hosts.size() - 1)(engine);
                } else {
                    pos = std::min_element(_uses.begin(), _uses.end()) - _uses.begin();
                }
                ++_uses[pos];
                return _hosts[pos];
            }
            bool empty(){
                std::unique_lock<std::mutex> lock(_mutex);
                return _hosts.empty();
            }

        private:
            std::mutex _mutex;
            size_t _idx = 0;
            std::vector<Address> _hosts;
            std::vector<size_t> _uses;
        };

        class Discoverer {
        public:
            using ptr = std::shared_ptr<Discoverer>;
            using CloseClientCB = std::function<void(const Address &)>;
            Discoverer(const Requestor::ptr &requestor, const CloseClientCB &cb)
            : _requestor(requestor),
            _close_client_cb(cb)
            {}
            bool serviceDiscover(const BaseConnection::ptr &conn, const std::string &method, Address &host,
                                 RoutingStrategy strategy = RoutingStrategy::RoundRobin){
                // 先查找发现的目标服务是否已有保存的主机信息
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto it = _method_hosts.find(method);
                    if (it != _method_hosts.end()){
                        if (!it->second->empty()){
                            host = it->second->chooseHost(strategy);
                            client_logger->DEBUG("服务发现 '%s': 从本地缓存中选择主机 %s:%d", method.c_str(), host.first.c_str(), host.second);
                            return true;   // 注意找到主机后返回的是true
                        }
                    }
                }
                client_logger->DEBUG("服务发现 '%s': 本地无缓存, 向注册中心请求", method.c_str());
                // 不存在就向服务中心发送服务发现请求
                auto svr_req = MessageFactory::create<ServiceRequest>();
                svr_req->setMsgId(UuId::uuId());
                svr_req->setMsgType(MsgType::REQ_SERVICE);
                svr_req->setServiceOptype(ServiceOpType::SERVICE_DISCOVERY);
                svr_req->setMethod(method);
                BaseMessage::ptr msg;
                bool ret = _requestor->send(conn, svr_req, msg);
                if (ret == false){
                    client_logger->ERROR("服务发现 '%s' 请求发送失败!", method.c_str());
                    return false;
                }
                auto svr_rsp=std::dynamic_pointer_cast<ServiceResponse>(msg);
                if (svr_rsp.get() == nullptr){
                    client_logger->ERROR("服务发现 '%s' 响应消息转换失败!", method.c_str());
                    return false;
                }
                if (svr_rsp->getRCode() != RCode::RCODE_OK){
                    client_logger->ERROR("服务发现 '%s' 失败! 原因: %s", method.c_str(), errReason(svr_rsp->getRCode()).c_str());
                    return false;
                }
                // 从响应中获取主机信息并建立新的映射关系保存
                std::unique_lock<std::mutex> lock(_mutex);
                auto method_host = std::make_shared<MethodHost>(svr_rsp->getHosts());
                if (method_host->empty()){
                    client_logger->ERROR("服务发现 '%s' 成功, 但未返回任何可用的服务主机!", method.c_str());
                    return false;
                }
                host = method_host->chooseHost(strategy);
                _method_hosts[method] = method_host;
                client_logger->INFO("服务发现 '%s' 成功, 缓存 %zu 个主机, 本次选择: %s:%d", method.c_str(), svr_rsp->getHosts().size(), host.first.c_str(), host.second);
                return true;
            }

            // 服务请求操作 服务上线与下线的回调处理——注册到Dispatcher事件分发器中
            void onServiceResquest(const BaseConnection::ptr &conn, ServiceRequest::ptr &svr_req){
                auto optype = svr_req->getServiceOpType();
                std::string method = svr_req->getMethod();
                auto host = svr_req->getHost();
                std::unique_lock<std::mutex> lock(_mutex);
                // 1.服务上线请求 找到对应的管理主机的对象 添加新的主机信息
                if (optype == ServiceOpType::SERVICE_ONLINE){
                    client_logger->INFO("服务上线通知: '%s' @ %s:%d", method.c_str(), host.first.c_str(), host.second);
                    auto it = _method_hosts.find(method);
                    if (it == _method_hosts.end()){
                        // 没有找到 就创建新的对象 建立新的映射关系
                        auto method_host=std::make_shared<MethodHost>();
                        method_host->addHost(svr_req->getHost());
                        _method_hosts.insert(std::make_pair(method, method_host));
                        return;
                    }
                    // 找到直接添加
                    it->second->addHost(svr_req->getHost());
                }
                // 2.服务下线请求 找到管理主机的对象 从中删除对应的主机信息
                else if (optype == ServiceOpType::SERVICE_OFFLINE){
                    client_logger->INFO("服务下线通知: '%s' @ %s:%d", method.c_str(), host.first.c_str(), host.second);
                    auto it = _method_hosts.find(method);
                    if (it != _method_hosts.end()){
                        it->second->removeHost(svr_req->getHost());
                    }
                    _close_client_cb(svr_req->getHost());
                }
            }

        private:
            std::mutex _mutex;
            std::unordered_map<std::string, MethodHost::ptr> _method_hosts;
            Requestor::ptr _requestor;
            CloseClientCB _close_client_cb;
        };
    }
}