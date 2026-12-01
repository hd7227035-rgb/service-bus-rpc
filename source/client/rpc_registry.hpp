#pragma once
// Provider 发送注册请求，Discoverer 缓存方法的主机列表并按策略选址。
// LeastUsed 是本客户端累计分配次数，不是服务端实时负载；见 GRADUATION_DEFENSE_GUIDE.md §7。

#include "../common/message.hpp"
#include "../common/net.hpp"
#include "requestor.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <random>

namespace myrpc {
    namespace client {
        // 负载均衡与选路策略：新增基于调用反馈的客户端自适应选路算法（Adaptive）
        enum class RoutingStrategy { RoundRobin, Random, LeastUsed, Adaptive };

        enum class NodeHealthState {
            Healthy = 0,       // 正常健康节点，参与综合打分选路
            PendingProbe = 1,  // 反馈过期或表现较差，标记为待探测
            CoolingDown = 2,   // 冷却期限频等待中，避免探测风暴
            Probing = 3        // 正在进行限量单请求探测
        };

        struct HostFeedback {
            Address host;
            double avg_latency_ms = 0.0;
            double failure_rate = 0.0;
            uint32_t consecutive_failures = 0;
            uint32_t inflight = 0;
            uint64_t total_calls = 0;
            uint64_t success_calls = 0;
            int64_t last_feedback_age_ms = -1;
            NodeHealthState state = NodeHealthState::Healthy;
        };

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
            static constexpr size_t kWindowSize = 20;
            static constexpr uint32_t kConsecutiveFailThreshold = 3;
            static constexpr double kFailureRateThreshold = 0.5;
            static constexpr double kEwmaAlpha = 0.3;
            static constexpr int64_t kFeedbackExpireMs = 30000;
            static constexpr int64_t kProbeTimeoutMs = 5000;
            static constexpr int kBaseCooldownMs = 2000;
            static constexpr int kMaxCooldownMs = 16000;

            MethodHost(){}
            MethodHost(const std::vector<Address> &hosts) {
                for (const auto &h : hosts) addHostUnlocked(h);
            }

            void addHost(const Address &host){
                std::unique_lock<std::mutex> lock(_mutex);
                addHostUnlocked(host);
            }
            void removeHost(const Address &host){
                std::unique_lock<std::mutex> lock(_mutex);
                for (size_t i = 0; i < _hosts.size(); ++i){
                    if (_hosts[i] == host){
                        _hosts.erase(_hosts.begin() + i);
                        _uses.erase(_uses.begin() + i);
                        _metrics.erase(_metrics.begin() + i);
                        break;
                    }
                }
            }
            Address chooseHost(RoutingStrategy strategy = RoutingStrategy::RoundRobin){
                std::unique_lock<std::mutex> lock(_mutex);
                return chooseHostUnlocked(strategy, false);
            }
            Address beginCall(RoutingStrategy strategy){
                std::unique_lock<std::mutex> lock(_mutex);
                return chooseHostUnlocked(strategy, true);
            }
            void recordFeedback(const Address &host, double latency_ms, bool success,
                                bool decrement_inflight = true, bool count_as_node_failure = true){
                std::unique_lock<std::mutex> lock(_mutex);
                auto now = std::chrono::steady_clock::now();
                for (size_t i = 0; i < _hosts.size(); ++i){
                    if (_hosts[i] != host) continue;
                    auto &m = _metrics[i];
                    if (decrement_inflight && m.inflight > 0) --m.inflight;
                    bool was_probing = (m.state == NodeHealthState::Probing) || m.probe_inflight;
                    // 客户端入参校验失败（RCODE_INVALID_PARAMS）属于调用方传参问题，仅释放并发槽位，不惩罚健康服务节点
                    if (!success && !count_as_node_failure) {
                        if (was_probing) {
                            m.probe_inflight = false;
                            m.state = NodeHealthState::PendingProbe;
                        }
                        break;
                    }
                    m.probe_inflight = false;
                    m.has_feedback = true;
                    m.last_feedback_at = now;
                    ++m.total_calls;
                    if (success) ++m.success_calls;

                    const double sample_ms = std::max(0.0, latency_ms);
                    m.window.emplace_back(sample_ms, success);
                    if (m.window.size() > kWindowSize) m.window.pop_front();
                    if (!m.has_latency) {
                        m.ewma_latency_ms = sample_ms;
                        m.has_latency = true;
                    } else if (was_probing && success) {
                        m.ewma_latency_ms = sample_ms;
                    } else {
                        m.ewma_latency_ms = kEwmaAlpha * sample_ms + (1.0 - kEwmaAlpha) * m.ewma_latency_ms;
                    }

                    if (success) {
                        m.consecutive_failures = 0;
                        m.cooldown_ms = kBaseCooldownMs;
                        if (was_probing) {
                            // 探测成功后清理窗口中的历史失败样本，使节点平滑恢复参与选路
                            m.window.clear();
                            m.window.emplace_back(sample_ms, true);
                            m.state = NodeHealthState::Healthy;
                        } else if (m.window.size() < 5 || calcFailureRate(m) < kFailureRateThreshold) {
                            m.state = NodeHealthState::Healthy;
                        }
                    } else {
                        ++m.consecutive_failures;
                        if (was_probing) {
                            m.cooldown_ms = std::min(m.cooldown_ms * 2, kMaxCooldownMs);
                            m.state = NodeHealthState::CoolingDown;
                            m.next_probe_at = now + std::chrono::milliseconds(m.cooldown_ms);
                        } else if (m.consecutive_failures >= kConsecutiveFailThreshold ||
                                   (m.window.size() >= 5 && calcFailureRate(m) >= kFailureRateThreshold)) {
                            m.cooldown_ms = kBaseCooldownMs;
                            m.state = NodeHealthState::CoolingDown;
                            m.next_probe_at = now + std::chrono::milliseconds(m.cooldown_ms);
                        }
                    }
                    break;
                }
            }
            std::vector<HostFeedback> feedbackSnapshot(){
                std::unique_lock<std::mutex> lock(_mutex);
                auto now = std::chrono::steady_clock::now();
                std::vector<HostFeedback> result;
                result.reserve(_hosts.size());
                for (size_t i = 0; i < _hosts.size(); ++i){
                    const auto &m = _metrics[i];
                    HostFeedback fb;
                    fb.host = _hosts[i];
                    fb.avg_latency_ms = calcAvgLatency(m);
                    fb.failure_rate = calcFailureRate(m);
                    fb.consecutive_failures = m.consecutive_failures;
                    fb.inflight = m.inflight;
                    fb.total_calls = m.total_calls;
                    fb.success_calls = m.success_calls;
                    fb.state = m.state;
                    if (m.has_feedback) {
                        fb.last_feedback_age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - m.last_feedback_at).count();
                    }
                    result.push_back(fb);
                }
                return result;
            }
            bool empty(){
                std::unique_lock<std::mutex> lock(_mutex);
                return _hosts.empty();
            }
            void resetFeedback(){
                std::unique_lock<std::mutex> lock(_mutex);
                _idx = 0;
                for (size_t i = 0; i < _hosts.size(); ++i){
                    _uses[i] = 0;
                    uint32_t current_inflight = _metrics[i].inflight;
                    _metrics[i] = HostMetrics{};
                    _metrics[i].inflight = current_inflight;
                }
            }

        private:
            struct HostMetrics {
                std::deque<std::pair<double, bool>> window;
                uint32_t consecutive_failures = 0;
                uint32_t inflight = 0;
                uint64_t total_calls = 0;
                uint64_t success_calls = 0;
                double ewma_latency_ms = 0.0;
                bool has_latency = false;
                std::chrono::steady_clock::time_point last_feedback_at{};
                bool has_feedback = false;
                NodeHealthState state = NodeHealthState::Healthy;
                std::chrono::steady_clock::time_point next_probe_at{};
                std::chrono::steady_clock::time_point last_probe_at{};
                int cooldown_ms = kBaseCooldownMs;
                bool probe_inflight = false;
            };

            void addHostUnlocked(const Address &host){
                if (std::find(_hosts.begin(), _hosts.end(), host) != _hosts.end()) return;
                _hosts.push_back(host);
                _uses.push_back(0);
                _metrics.emplace_back();
            }
            static double calcAvgLatency(const HostMetrics &m){
                if (!m.has_latency) return 0.0;
                return m.ewma_latency_ms;
            }
            static double calcFailureRate(const HostMetrics &m){
                if (m.window.empty()) return 0.0;
                size_t fails = 0;
                for (const auto &entry : m.window) if (!entry.second) ++fails;
                return static_cast<double>(fails) / static_cast<double>(m.window.size());
            }
            Address chooseHostUnlocked(RoutingStrategy strategy, bool track_inflight){
                if (_hosts.empty()) return {};
                size_t pos = 0;
                if (strategy == RoutingStrategy::RoundRobin) {
                    pos = _idx++ % _hosts.size();
                } else if (strategy == RoutingStrategy::Random) {
                    thread_local std::mt19937 engine(std::random_device{}());
                    pos = std::uniform_int_distribution<size_t>(0, _hosts.size() - 1)(engine);
                } else if (strategy == RoutingStrategy::LeastUsed) {
                    pos = std::min_element(_uses.begin(), _uses.end()) - _uses.begin();
                } else {
                    pos = chooseAdaptiveUnlocked();
                }
                ++_uses[pos];
                if (track_inflight) ++_metrics[pos].inflight;
                return _hosts[pos];
            }
            size_t chooseAdaptiveUnlocked(){
                auto now = std::chrono::steady_clock::now();
                // 1. 检查健康节点反馈是否已过期，若过期则标记为待探测；同时回收超时未响应的探测锁
                for (size_t i = 0; i < _hosts.size(); ++i){
                    auto &m = _metrics[i];
                    if (m.state == NodeHealthState::Healthy && m.has_feedback) {
                        auto age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - m.last_feedback_at).count();
                        if (age_ms >= kFeedbackExpireMs) {
                            m.state = NodeHealthState::PendingProbe;
                            m.next_probe_at = now;
                        }
                    } else if (m.state == NodeHealthState::Probing && m.probe_inflight) {
                        auto probe_age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - m.last_probe_at).count();
                        if (probe_age_ms >= kProbeTimeoutMs) {
                            m.probe_inflight = false;
                            if (m.inflight > 0) --m.inflight;
                            ++m.consecutive_failures;
                            m.cooldown_ms = std::min(m.cooldown_ms * 2, kMaxCooldownMs);
                            m.state = NodeHealthState::CoolingDown;
                            m.next_probe_at = now + std::chrono::milliseconds(m.cooldown_ms);
                        }
                    }
                }
                // 2. 异常/过期节点限频探测：仅在冷却间隔到期且无在途探测时放行 1 个请求
                for (size_t i = 0; i < _hosts.size(); ++i){
                    auto &m = _metrics[i];
                    if ((m.state == NodeHealthState::PendingProbe || m.state == NodeHealthState::CoolingDown) &&
                        !m.probe_inflight && now >= m.next_probe_at) {
                        m.state = NodeHealthState::Probing;
                        m.probe_inflight = true;
                        m.last_probe_at = now;
                        return i;
                    }
                }
                // 3. 从健康节点中基于 延迟 + 失败率 + 在途请求数 计算综合代价选最优
                size_t best_healthy = _hosts.size();
                double best_score = std::numeric_limits<double>::max();
                for (size_t i = 0; i < _hosts.size(); ++i){
                    const auto &m = _metrics[i];
                    if (m.state != NodeHealthState::Healthy) continue;
                    double avg_lat = m.window.empty() ? 1.0 : std::max(0.05, calcAvgLatency(m));
                    double fail_rate = calcFailureRate(m);
                    double score = avg_lat * (1.0 + fail_rate * 8.0) * (1.0 + m.inflight * 0.35);
                    if (best_healthy == _hosts.size() || score < best_score - 1e-6 ||
                        (std::abs(score - best_score) <= 1e-6 && _uses[i] < _uses[best_healthy])) {
                        best_healthy = i;
                        best_score = score;
                    }
                }
                if (best_healthy != _hosts.size()) return best_healthy;
                // 4. 若全部节点均处于冷却/探测中，退化选择连续失败最少且负载最低的节点兜底
                size_t fallback = 0;
                for (size_t i = 1; i < _hosts.size(); ++i){
                    const auto &a = _metrics[i];
                    const auto &b = _metrics[fallback];
                    if (a.consecutive_failures < b.consecutive_failures ||
                        (a.consecutive_failures == b.consecutive_failures && a.inflight < b.inflight)) {
                        fallback = i;
                    }
                }
                return fallback;
            }

            std::mutex _mutex;
            size_t _idx = 0;
            std::vector<Address> _hosts;
            std::vector<size_t> _uses;
            std::vector<HostMetrics> _metrics;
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
                return discoverInternal(conn, method, host, strategy, false);
            }
            bool beginCall(const BaseConnection::ptr &conn, const std::string &method, Address &host,
                           RoutingStrategy strategy = RoutingStrategy::RoundRobin){
                return discoverInternal(conn, method, host, strategy, true);
            }
            void recordFeedback(const std::string &method, const Address &host, double latency_ms,
                                bool success, bool decrement_inflight = true, bool count_as_node_failure = true){
                MethodHost::ptr mh;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto it = _method_hosts.find(method);
                    if (it == _method_hosts.end()) return;
                    mh = it->second;
                }
                mh->recordFeedback(host, latency_ms, success, decrement_inflight, count_as_node_failure);
            }
            std::map<std::string, std::vector<HostFeedback>> feedbackSnapshot(){
                std::map<std::string, MethodHost::ptr> copy;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    for (const auto &entry : _method_hosts) copy.emplace(entry.first, entry.second);
                }
                std::map<std::string, std::vector<HostFeedback>> result;
                for (const auto &entry : copy) result.emplace(entry.first, entry.second->feedbackSnapshot());
                return result;
            }
            void resetFeedback(){
                std::vector<MethodHost::ptr> copy;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    for (const auto &entry : _method_hosts) copy.push_back(entry.second);
                }
                for (auto &mh : copy) mh->resetFeedback();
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
            bool discoverInternal(const BaseConnection::ptr &conn, const std::string &method, Address &host,
                                  RoutingStrategy strategy, bool track_inflight){
                {
                    MethodHost::ptr cached;
                    {
                        std::unique_lock<std::mutex> lock(_mutex);
                        auto it = _method_hosts.find(method);
                        if (it != _method_hosts.end()) cached = it->second;
                    }
                    if (cached && !cached->empty()){
                        host = track_inflight ? cached->beginCall(strategy) : cached->chooseHost(strategy);
                        client_logger->DEBUG("服务发现 '%s': 从本地缓存中选择主机 %s:%d", method.c_str(), host.first.c_str(), host.second);
                        return true;
                    }
                }
                client_logger->DEBUG("服务发现 '%s': 本地无缓存, 向注册中心请求", method.c_str());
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
                auto svr_rsp = std::dynamic_pointer_cast<ServiceResponse>(msg);
                if (svr_rsp.get() == nullptr){
                    client_logger->ERROR("服务发现 '%s' 响应消息转换失败!", method.c_str());
                    return false;
                }
                if (svr_rsp->getRCode() != RCode::RCODE_OK){
                    client_logger->ERROR("服务发现 '%s' 失败! 原因: %s", method.c_str(), errReason(svr_rsp->getRCode()).c_str());
                    return false;
                }
                MethodHost::ptr method_host;
                {
                    std::unique_lock<std::mutex> lock(_mutex);
                    auto it = _method_hosts.find(method);
                    if (it != _method_hosts.end() && !it->second->empty()){
                        method_host = it->second;
                        for (const auto &h : svr_rsp->getHosts()) method_host->addHost(h);
                    } else {
                        method_host = std::make_shared<MethodHost>(svr_rsp->getHosts());
                        if (!method_host->empty()) _method_hosts[method] = method_host;
                    }
                }
                if (method_host->empty()){
                    client_logger->ERROR("服务发现 '%s' 成功, 但未返回任何可用的服务主机!", method.c_str());
                    return false;
                }
                host = track_inflight ? method_host->beginCall(strategy) : method_host->chooseHost(strategy);
                client_logger->INFO("服务发现 '%s' 成功, 缓存 %zu 个主机, 本次选择: %s:%d", method.c_str(), svr_rsp->getHosts().size(), host.first.c_str(), host.second);
                return true;
            }
            std::mutex _mutex;
            std::unordered_map<std::string, MethodHost::ptr> _method_hosts;
            Requestor::ptr _requestor;
            CloseClientCB _close_client_cb;
        };
    }
}