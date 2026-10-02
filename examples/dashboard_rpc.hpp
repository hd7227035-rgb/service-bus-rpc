#pragma once
#include "source/common/net.hpp"
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <future>
#include <functional>
#include <thread>

namespace myrpc::dashboard {
struct RpcResult {
    int status = 502;
    std::string error;
    Json::Value value;
};

// 此管理入口只连接本机已注册节点；所有套接字操作共用一个截止时间。
inline RpcResult invokeLocal(const Address& host, const std::string& method, const Json::Value& params) {
    if (host.first != "127.0.0.1" || host.second < 1 || host.second > 65535)
        return {400, "仅支持本机 127.0.0.1 的服务节点", {}};
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return {502, "无法创建 RPC 连接", {}};
    struct Guard { int fd; ~Guard() { ::close(fd); } } guard{fd};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    auto ready = [&](short events) {
        while (true) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) return false;
            pollfd p{fd, events, 0};
            int result = ::poll(&p, 1, static_cast<int>(left));
            if (result < 0 && errno == EINTR) continue;
            return result > 0 && (p.revents & events) != 0;
        }
    };
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(host.second));
    ::inet_pton(AF_INET, host.first.c_str(), &addr.sin_addr);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 && errno != EINPROGRESS)
        return {502, "无法连接服务节点", {}};
    if (!ready(POLLOUT)) return {504, "连接服务节点超时", {}};
    int err = 0; socklen_t len = sizeof(err);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err)
        return {502, "服务节点连接失败", {}};
    auto request = MessageFactory::create<RpcRequest>();
    request->setMsgType(MsgType::REQ_RPC);
    request->setMsgId(UuId::uuId());
    request->setMethod(method);
    request->setParameters(params);
    LVProtocal protocol;
    const auto bytes = protocol.serialize(request);
    if (bytes.size() > 8192) return {400, "RPC 请求过大", {}};
    size_t sent = 0;
    while (sent < bytes.size()) {
        if (!ready(POLLOUT)) return {504, "发送 RPC 请求超时", {}};
        ssize_t n = ::send(fd, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL);
        if (n > 0) sent += static_cast<size_t>(n);
        else if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        else return {502, "发送 RPC 请求失败", {}};
    }
    std::string response;
    size_t expected = 4;
    while (response.size() < expected) {
        if (!ready(POLLIN)) return {504, "等待 RPC 响应超时", {}};
        char buffer[4096];
        ssize_t n = ::recv(fd, buffer, std::min(sizeof(buffer), expected - response.size()), 0);
        if (n > 0) response.append(buffer, static_cast<size_t>(n));
        else if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        else return {502, "RPC 连接已断开", {}};
        if (response.size() == 4 && expected == 4) {
            uint32_t size;
            std::memcpy(&size, response.data(), 4);
            expected = static_cast<size_t>(ntohl(size)) + 4;
            if (expected < 12 || expected > 65536) return {502, "无效的 RPC 响应长度", {}};
        }
    }
    uint32_t type, idlen;
    std::memcpy(&type, response.data() + 4, 4);
    std::memcpy(&idlen, response.data() + 8, 4);
    idlen = ntohl(idlen);
    if (ntohl(type) != static_cast<uint32_t>(MsgType::RSP_RPC) || idlen > expected - 12 ||
        response.substr(12, idlen) != request->getMsgId())
        return {502, "RPC 响应类型或请求 ID 不匹配", {}};
    Json::Value payload;
    if (!JsonUtil::unserialize(response.substr(12 + idlen), payload) ||
        !payload.isObject() || !payload.isMember(KEY_RCODE) || !payload[KEY_RCODE].isIntegral() ||
        !payload.isMember(KEY_RESULT))
        return {502, "RPC 响应格式错误", {}};
    RpcResponse reply;
    if (!reply.unserialize(response.substr(12 + idlen)))
        return {502, "RPC 响应格式错误", {}};
    if (reply.getRCode() != RCode::RCODE_OK)
        return {422, errReason(reply.getRCode()), {}};
    return {200, "", reply.getResult()};
}
// 监控台的异步适配层：RPC 网络操作有独立 2 秒截止时间；不冒充框架 RpcCaller API。
inline std::future<RpcResult> invokeFuture(Address host, std::string method, Json::Value params) {
    return std::async(std::launch::async, [host, method = std::move(method), params = std::move(params)] {
        return invokeLocal(host, method, params);
    });
}
inline void invokeCallback(Address host, std::string method, Json::Value params,
                           std::function<void(RpcResult)> done) {
    std::thread([host, method = std::move(method), params = std::move(params), done = std::move(done)] {
        try { done(invokeLocal(host, method, params)); }
        catch (...) { try { done({502, "RPC 调用失败", {}}); } catch (...) {} }
    }).detach();
}
} // namespace myrpc::dashboard
