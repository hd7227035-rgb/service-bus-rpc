#pragma once
// 演示节点集群动态扩缩容管理器：支持界面按钮与终端脚本联动上下线 8083..8090 节点池
#include "source/common/message.hpp"
#include "topic_http.hpp"
#include <jsoncpp/json/json.h>
#include <csignal>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace myrpc::dashboard {

struct DemoNodeSlot {
    int port;
    std::string label;
    std::string binary; // "rpc_example" or "demo_services"
    bool standby;
};

class NodeManager {
public:
    NodeManager(int registry_port, std::string build_dir)
        : registry_port_(registry_port), build_dir_(std::move(build_dir)) {
        slots_ = {
            {8083, "计算节点-1 (基础副本)", "rpc_example", false},
            {8084, "微服务节点-1 (全量业务)", "demo_services", false},
            {8085, "计算节点-2 (压测/故障实验)", "rpc_example", false},
            {8086, "微服务节点-2 (全量副本)", "demo_services", false},
            {8087, "备用扩容节点-A (计算)", "rpc_example", true},
            {8088, "备用扩容节点-B (微服务)", "demo_services", true},
            {8089, "备用扩容节点-C (计算)", "rpc_example", true},
            {8090, "备用扩容节点-D (微服务)", "demo_services", true}
        };
    }

    ~NodeManager() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [port, pid] : spawned_pids_) {
            if (pid > 0 && kill(pid, 0) == 0) {
                kill(pid, SIGTERM);
                waitpid(pid, nullptr, WNOHANG);
            }
        }
    }

    bool isManagedPort(int port) const {
        for (const auto& s : slots_) if (s.port == port) return true;
        return false;
    }

    bool startNode(int port, std::string& error_out, int& pid_out) {
        std::lock_guard<std::mutex> lock(mutex_);
        const DemoNodeSlot* slot = findSlot(port);
        if (!slot) {
            error_out = "仅支持管理预设演示节点端口 8083..8090";
            return false;
        }
        reapZombiesLocked();
        pid_t existing = readPidFile(port);
        if (existing > 0 && kill(existing, 0) == 0) {
            pid_out = existing;
            return true;
        }
        const std::string exe_path = build_dir_ + "/" + slot->binary;
        if (access(exe_path.c_str(), X_OK) != 0) {
            error_out = "找不到可执行文件: " + exe_path;
            return false;
        }
        std::error_code ec;
        std::filesystem::create_directories(pidDir(), ec);
        std::filesystem::create_directories(logDir(), ec);

        const std::string log_path = logDir() + "/node-" + std::to_string(port) + ".log";
        const std::string port_str = std::to_string(port);
        const std::string reg_str = std::to_string(registry_port_);

        pid_t pid = fork();
        if (pid < 0) {
            error_out = "fork 启动节点失败";
            return false;
        }
        if (pid == 0) {
            // 子进程：重定向输出到日志文件，避免占用父进程终端
            int fd = open(log_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) {
                dup2(fd, STDOUT_FILENO);
                dup2(fd, STDERR_FILENO);
                close(fd);
            }
            execl(exe_path.c_str(), slot->binary.c_str(), "--registry",
                  port_str.c_str(), reg_str.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }

        spawned_pids_[port] = pid;
        writePidFile(port, pid);
        pid_out = pid;

        // 稍微等待节点完成启动并向注册中心注册
        for (int i = 0; i < 20; ++i) {
            int status = 0;
            if (waitpid(pid, &status, WNOHANG) == pid) {
                spawned_pids_.erase(port);
                removePidFile(port);
                error_out = "节点启动后立即退出（端口可能已被占用），请检查日志 " + log_path;
                return false;
            }
            std::string dummy;
            if (topic_http::request(port + 11000, "/fault", "", dummy)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return true;
    }

    bool stopNode(int port, std::string& error_out) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!findSlot(port)) {
            error_out = "仅支持管理预设演示节点端口 8083..8090";
            return false;
        }
        reapZombiesLocked();
        pid_t pid = 0;
        auto it = spawned_pids_.find(port);
        if (it != spawned_pids_.end()) pid = it->second;
        if (pid <= 0) pid = readPidFile(port);
        if (pid <= 0 || kill(pid, 0) != 0) {
            removePidFile(port);
            spawned_pids_.erase(port);
            error_out = "该节点当前未运行（或未由控制台/脚本记录 PID）";
            return false;
        }
        kill(pid, SIGTERM);
        for (int i = 0; i < 20; ++i) {
            if (waitpid(pid, nullptr, WNOHANG) == pid) break;
            if (kill(pid, 0) != 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (kill(pid, 0) == 0) {
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, WNOHANG);
        }
        spawned_pids_.erase(port);
        removePidFile(port);
        return true;
    }

    Json::Value listJson(const std::map<std::string, std::set<Address>>& live_snapshot) {
        std::lock_guard<std::mutex> lock(mutex_);
        reapZombiesLocked();
        std::map<int, std::vector<std::string>> live_methods_by_port;
        for (const auto& [method, hosts] : live_snapshot) {
            for (const auto& [ip, port] : hosts) {
                if (ip == "127.0.0.1") live_methods_by_port[port].push_back(method);
            }
        }

        Json::Value rows(Json::arrayValue);
        std::set<int> known_ports;
        for (const auto& s : slots_) {
            known_ports.insert(s.port);
            Json::Value item(Json::objectValue);
            const auto& methods = live_methods_by_port[s.port];
            bool online = !methods.empty();
            pid_t pid = readPidFile(s.port);
            if (pid > 0 && kill(pid, 0) != 0) pid = 0;
            item["port"] = s.port;
            item["host"] = "127.0.0.1";
            item["label"] = s.label;
            item["binary"] = s.binary;
            item["standby"] = s.standby;
            item["managed"] = true;
            item["online"] = online;
            item["pid"] = static_cast<int>(pid);
            item["method_count"] = static_cast<int>(methods.size());
            Json::Value mlist(Json::arrayValue);
            for (const auto& m : methods) mlist.append(m);
            item["methods"] = mlist;
            fillFaultInfo(s.port, online, item);
            rows.append(item);
        }

        // 同时展示外部终端任意端口新启动并注册的自定义节点（零硬编码！）
        for (const auto& [port, methods] : live_methods_by_port) {
            if (known_ports.count(port)) continue;
            Json::Value item(Json::objectValue);
            item["port"] = port;
            item["host"] = "127.0.0.1";
            item["label"] = "外部动态接入节点";
            item["binary"] = "external";
            item["standby"] = false;
            item["managed"] = false;
            item["online"] = true;
            item["pid"] = 0;
            item["method_count"] = static_cast<int>(methods.size());
            Json::Value mlist(Json::arrayValue);
            for (const auto& m : methods) mlist.append(m);
            item["methods"] = mlist;
            fillFaultInfo(port, true, item);
            rows.append(item);
        }
        return rows;
    }

private:
    const DemoNodeSlot* findSlot(int port) const {
        for (const auto& s : slots_) if (s.port == port) return &s;
        return nullptr;
    }
    std::string pidDir() const { return build_dir_ + "/demo-pids"; }
    std::string logDir() const { return build_dir_ + "/demo-logs"; }
    std::string pidFilePath(int port) const {
        return pidDir() + "/node-" + std::to_string(port) + ".pid";
    }
    pid_t readPidFile(int port) const {
        std::ifstream in(pidFilePath(port));
        int pid = 0;
        if (in >> pid && pid > 1) return static_cast<pid_t>(pid);
        return 0;
    }
    void writePidFile(int port, pid_t pid) const {
        std::ofstream out(pidFilePath(port), std::ios::trunc);
        if (out) out << pid << "\n";
    }
    void removePidFile(int port) const {
        std::error_code ec;
        std::filesystem::remove(pidFilePath(port), ec);
    }
    void reapZombiesLocked() {
        for (auto it = spawned_pids_.begin(); it != spawned_pids_.end(); ) {
            int status = 0;
            if (waitpid(it->second, &status, WNOHANG) == it->second) {
                removePidFile(it->first);
                it = spawned_pids_.erase(it);
            } else {
                ++it;
            }
        }
    }
    static void fillFaultInfo(int port, bool online, Json::Value& item) {
        item["fault_mode"] = "normal";
        item["delay_ms"] = 0;
        item["fail_rate"] = 0;
        item["fault_controllable"] = false;
        item["qps_60s"] = 0.0;
        item["avg_ms"] = 0.0;
        item["p99_ms"] = 0.0;
        item["total_calls"] = Json::UInt64(0);
        if (!online) return;
        std::string text;
        if (topic_http::request(port + 11000, "/fault", "", text)) {
            Json::Value info;
            Json::CharReaderBuilder reader;
            std::istringstream in(text);
            std::string errs;
            if (Json::parseFromStream(reader, in, &info, &errs) && info.isObject()) {
                item["fault_mode"] = info.get("mode", "normal").asString();
                item["delay_ms"] = info.get("delay_ms", 0).asInt();
                item["fail_rate"] = info.get("fail_rate", 0).asInt();
                item["fault_controllable"] = true;
                if (info.isMember("metrics") && info["metrics"].isObject()) {
                    const auto& m = info["metrics"];
                    item["qps_60s"] = m.get("qps_60s", 0.0).asDouble();
                    item["avg_ms"] = m.get("avg_ms", 0.0).asDouble();
                    item["p99_ms"] = m.get("p99_ms", 0.0).asDouble();
                    item["total_calls"] = m.get("total_calls", Json::UInt64(0));
                }
            }
        }
    }

    int registry_port_;
    std::string build_dir_;
    std::vector<DemoNodeSlot> slots_;
    std::mutex mutex_;
    std::map<int, pid_t> spawned_pids_;
};

} // namespace myrpc::dashboard
