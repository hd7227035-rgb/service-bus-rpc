#pragma once
// MySQL 同步串行 ServiceStore：构造时检查 RPC/主题表并重置遗留在线标记。
// 记录主题操作不代表重启后自动恢复 TCP 订阅；迁移/认证/跨进程数据边界见 GRADUATION_DEFENSE_GUIDE.md。

#include "service_store.hpp"
#include "method_schema.hpp"
#include <mysql/mysql.h>
#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace myrpc::database {
// 同步、串行的最小实现：不要在高 QPS 路径复用；失败时抛出异常，由启动者处理。
class MySQLServiceStore final : public ServiceStore {
public:
    MySQLServiceStore(const std::string& host, unsigned int port, const std::string& user,
                      const std::string& password, const std::string& database,
                      bool reset_providers_on_init = true) {
        db_ = mysql_init(nullptr);
        if (!db_) throw std::runtime_error("mysql_init failed");
        if (!mysql_real_connect(db_, host.c_str(), user.c_str(), password.c_str(),
                                database.c_str(), port, nullptr, 0)) {
            std::string error = mysql_error(db_);
            mysql_close(db_);
            db_ = nullptr;
            throw std::runtime_error("MySQL connect: " + error);
        }
        try {
            exec("SELECT method_name FROM rpc_methods LIMIT 0");
            MYSQL_RES* check = mysql_store_result(db_);
            if (!check) throw std::runtime_error(mysql_error(db_));
            mysql_free_result(check);
            exec("SELECT id FROM provider_events LIMIT 0");
            check = mysql_store_result(db_);
            if (!check) throw std::runtime_error(mysql_error(db_));
            mysql_free_result(check);
            exec("SELECT parameter_schema FROM rpc_methods LIMIT 0");
            check = mysql_store_result(db_);
            if (!check) throw std::runtime_error(mysql_error(db_));
            mysql_free_result(check);
            exec("SELECT id FROM rpc_call_records LIMIT 0");
            check = mysql_store_result(db_);
            if (!check) throw std::runtime_error(mysql_error(db_));
            mysql_free_result(check);
            exec("SELECT method_name FROM rpc_parameters LIMIT 0");
            check = mysql_store_result(db_);
            if (!check) throw std::runtime_error(mysql_error(db_));
            mysql_free_result(check);
            if (reset_providers_on_init) {
                exec("UPDATE service_providers SET status='offline' WHERE status='online'");
            }
            exec("SELECT id FROM topics LIMIT 0");
            check = mysql_store_result(db_);
            if (!check) throw std::runtime_error(mysql_error(db_));
            mysql_free_result(check);
            initExtraTables();
        } catch (...) {
            mysql_close(db_);
            db_ = nullptr;
            throw;
        }
    }
    ~MySQLServiceStore() override { if (db_) mysql_close(db_); }
    MySQLServiceStore(const MySQLServiceStore&) = delete;
    MySQLServiceStore& operator=(const MySQLServiceStore&) = delete;

    void markOnline(const std::string& method, const Address& host) override {
        std::lock_guard<std::mutex> lock(mutex_);
        executeUpdate("INSERT INTO service_providers (service_name, host_ip, host_port, status, last_heartbeat) "
                      "VALUES (?, ?, ?, 'online', CURRENT_TIMESTAMP) ON DUPLICATE KEY UPDATE "
                      "status='online', last_heartbeat=CURRENT_TIMESTAMP", method, host);
        exec(("INSERT INTO provider_events(method_name,host_ip,host_port,event_type) VALUES(" +
              quote(method) + "," + quote(host.first) + "," + std::to_string(host.second) + ",'online')").c_str());
    }
    void markOffline(const std::string& method, const Address& host) override {
        std::lock_guard<std::mutex> lock(mutex_);
        executeUpdate("UPDATE service_providers SET status='offline' "
                      "WHERE service_name=? AND host_ip=? AND host_port=?", method, host);
        exec(("INSERT INTO provider_events(method_name,host_ip,host_port,event_type) VALUES(" +
              quote(method) + "," + quote(host.first) + "," + std::to_string(host.second) + ",'offline')").c_str());
    }
    std::vector<ServiceRecord> snapshot() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec("SELECT service_name, host_ip, host_port, status FROM service_providers");
        MYSQL_RES* result = mysql_store_result(db_);
        if (!result) throw std::runtime_error(mysql_error(db_));
        std::vector<ServiceRecord> records;
        MYSQL_ROW row;
        while ((row = mysql_fetch_row(result))) {
            records.push_back({row[0], {row[1], std::stoi(row[2])}, std::string(row[3]) == "online"});
        }
        mysql_free_result(result);
        return records;
    }
    bool registerSchema(const std::string& method, const Json::Value& fields) override {
        if (method.empty() || method.size() > 128 || (!fields.isNull() && !validSchema(fields))) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        // 不覆盖已经登记的不同描述；老版本注册无描述时仍可被新版本补充。
        const auto name = quote(method);
        exec("START TRANSACTION");
        try {
            exec(("INSERT INTO rpc_methods(method_name) VALUES(" + name + ") ON DUPLICATE KEY UPDATE method_name=method_name").c_str());
            exec(("SELECT parameter_schema FROM rpc_methods WHERE method_name=" + name + " FOR UPDATE").c_str());
            MYSQL_RES* res = mysql_store_result(db_);
            if (!res) throw std::runtime_error(mysql_error(db_));
            MYSQL_ROW row = mysql_fetch_row(res);
            std::string existing = row && row[0] ? row[0] : "";
            mysql_free_result(res);
            if (fields.isNull()) {
                if (!existing.empty()) { exec("ROLLBACK"); return false; }
                exec("COMMIT"); return true;
            }
            Json::CharReaderBuilder reader;
            Json::Value prior;
            std::string errors;
            std::istringstream stream(existing);
            if (!existing.empty() && (!Json::parseFromStream(reader, stream, &prior, &errors) || prior != fields)) {
                exec("ROLLBACK"); return false;
            }
            if (!existing.empty()) { exec("COMMIT"); return true; }
            Json::StreamWriterBuilder writer;
            writer["indentation"] = "";
            exec(("UPDATE rpc_methods SET parameter_schema=" + quote(Json::writeString(writer, fields)) +
                  " WHERE method_name=" + name + " AND parameter_schema IS NULL").c_str());
            for (Json::ArrayIndex i = 0; i < fields.size(); ++i) {
                const auto& field = fields[i];
                exec(("INSERT INTO rpc_parameters(method_name,param_name,position_no,value_type) VALUES(" +
                      name + "," + quote(field["name"].asString()) + "," + std::to_string(i) + "," +
                      quote(field["type"].asString()) + ")").c_str());
            }
            exec("COMMIT");
        } catch (...) { exec("ROLLBACK"); throw; }
        return true;
    }
    Json::Value schema(const std::string& method) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec(("SELECT parameter_schema FROM rpc_methods WHERE method_name=" + quote(method)).c_str());
        MYSQL_RES* res = mysql_store_result(db_);
        if (!res) throw std::runtime_error(mysql_error(db_));
        MYSQL_ROW row = mysql_fetch_row(res);
        std::string value = row && row[0] ? row[0] : "";
        mysql_free_result(res);
        if (value.empty()) return Json::Value();
        Json::Value result;
        Json::CharReaderBuilder reader;
        std::string errors;
        std::istringstream stream(value);
        if (!Json::parseFromStream(reader, stream, &result, &errors)) throw std::runtime_error(errors);
        return result;
    }
    void recordCall(const std::string& method, const std::string& type, const Address& host,
                    bool success, double duration, const std::string& error) override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec(("INSERT INTO rpc_call_records(method_name,call_type,host_ip,host_port,success,duration_ms,error_summary) VALUES(" +
              quote(method) + "," + quote(type) + "," + (host.first.empty() ? "NULL" : quote(host.first)) +
              "," + (host.first.empty() ? "NULL" : std::to_string(host.second)) + "," +
              (success ? "1" : "0") + "," + std::to_string(duration) + "," + quote(error.substr(0, 255)) + ")").c_str());
    }
    Json::Value callHistory(unsigned int limit) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec(("SELECT id,method_name,call_type,host_ip,host_port,success,duration_ms,error_summary,created_at "
              "FROM rpc_call_records ORDER BY id DESC LIMIT " + std::to_string(std::min(limit, 100u))).c_str());
        MYSQL_RES* res = mysql_store_result(db_);
        if (!res) throw std::runtime_error(mysql_error(db_));
        Json::Value rows(Json::arrayValue);
        MYSQL_ROW row;
        while ((row = mysql_fetch_row(res))) {
            Json::Value item(Json::objectValue);
            item["id"] = Json::UInt64(std::stoull(row[0]));
            item["method"] = row[1]; item["callType"] = row[2];
            item["host"] = row[3] ? row[3] : "";
            item["port"] = row[4] ? std::stoi(row[4]) : 0;
            item["ok"] = std::string(row[5]) == "1";
            item["duration_ms"] = std::stod(row[6]);
            item["error"] = row[7]; item["created_at"] = row[8];
            rows.append(item);
        }
        mysql_free_result(res);
        return rows;
    }
    Json::Value eventHistory(unsigned int limit) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec(("SELECT id,method_name,host_ip,host_port,event_type,occurred_at FROM provider_events ORDER BY id DESC LIMIT " + std::to_string(std::min(limit, 100u))).c_str());
        MYSQL_RES* res = mysql_store_result(db_);
        if (!res) throw std::runtime_error(mysql_error(db_));
        Json::Value rows(Json::arrayValue); MYSQL_ROW row;
        while ((row = mysql_fetch_row(res))) {
            Json::Value item(Json::objectValue);
            item["id"] = Json::UInt64(std::stoull(row[0])); item["method"] = row[1];
            item["host"] = row[2]; item["port"] = std::stoi(row[3]); item["type"] = row[4];
            item["occurred_at"] = row[5]; rows.append(item);
        }
        mysql_free_result(res); return rows;
    }

    bool createTopic(const std::string& topic_name) override {
        if (topic_name.empty() || topic_name.size() > 128) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        try {
            exec(("INSERT INTO topics(topic_name, deleted_at) VALUES(" + quote(topic_name) +
                  ", NULL) ON DUPLICATE KEY UPDATE deleted_at=NULL, created_at=CURRENT_TIMESTAMP").c_str());
            exec(("INSERT INTO topic_events(topic_name,event_type) VALUES(" + quote(topic_name) + ",'created')").c_str());
            return true;
        } catch (...) { return false; }
    }

    bool removeTopic(const std::string& topic_name) override {
        std::lock_guard<std::mutex> lock(mutex_);
        try {
            exec(("UPDATE topics SET deleted_at=CURRENT_TIMESTAMP WHERE topic_name=" + quote(topic_name) + " AND deleted_at IS NULL").c_str());
            exec(("INSERT INTO topic_events(topic_name,event_type) VALUES(" + quote(topic_name) + ",'deleted')").c_str());
            return mysql_affected_rows(db_) > 0;
        } catch (...) { return false; }
    }

    bool recordTopicMessage(const std::string& topic_name, const std::string& message, const std::string& publisher) override {
        if (topic_name.empty() || message.size() > 65535) return false;
        std::lock_guard<std::mutex> lock(mutex_);
        try {
            exec(("INSERT INTO topic_messages(topic_name,message_body,publisher_info) VALUES(" +
                  quote(topic_name) + "," + quote(message) + "," + quote(publisher.substr(0, 256)) + ")").c_str());
            return true;
        } catch (...) { return false; }
    }

    bool recordSubscription(const std::string& topic_name, const std::string& subscriber, bool subscribe) override {
        std::lock_guard<std::mutex> lock(mutex_);
        try {
            if (subscribe) {
                exec(("INSERT INTO topic_subscriptions(topic_name,subscriber_info) VALUES(" +
                      quote(topic_name) + "," + quote(subscriber.substr(0, 256)) + ")").c_str());
                exec(("INSERT INTO topic_events(topic_name,event_type,event_data) VALUES(" +
                      quote(topic_name) + ",'subscribed'," + quote(subscriber.substr(0, 256)) + ")").c_str());
            } else {
                exec(("UPDATE topic_subscriptions SET unsubscribed_at=CURRENT_TIMESTAMP WHERE topic_name=" +
                      quote(topic_name) + " AND subscriber_info=" + quote(subscriber.substr(0, 256)) +
                      " AND unsubscribed_at IS NULL").c_str());
                exec(("INSERT INTO topic_events(topic_name,event_type,event_data) VALUES(" +
                      quote(topic_name) + ",'unsubscribed'," + quote(subscriber.substr(0, 256)) + ")").c_str());
            }
            return true;
        } catch (...) { return false; }
    }

    bool recordTopicEvent(const std::string& topic_name, const std::string& event_type, const std::string& event_data) override {
        std::lock_guard<std::mutex> lock(mutex_);
        try {
            exec(("INSERT INTO topic_events(topic_name,event_type,event_data) VALUES(" +
                  quote(topic_name) + "," + quote(event_type.substr(0, 32)) + "," + quote(event_data.substr(0, 512)) + ")").c_str());
            return true;
        } catch (...) { return false; }
    }

    Json::Value topicSnapshot() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec("SELECT t.topic_name, COUNT(DISTINCT s.subscriber_info) as sub_count, "
             "COUNT(DISTINCT m.id) as msg_count, MAX(m.published_at) as last_published "
             "FROM topics t LEFT JOIN topic_subscriptions s ON t.topic_name=s.topic_name AND s.unsubscribed_at IS NULL "
             "LEFT JOIN topic_messages m ON t.topic_name=m.topic_name "
             "WHERE t.deleted_at IS NULL GROUP BY t.topic_name ORDER BY t.created_at DESC");
        MYSQL_RES* res = mysql_store_result(db_);
        if (!res) throw std::runtime_error(mysql_error(db_));
        Json::Value rows(Json::arrayValue);
        MYSQL_ROW row;
        while ((row = mysql_fetch_row(res))) {
            Json::Value item(Json::objectValue);
            item["topic"] = row[0];
            item["subscribers"] = std::stoi(row[1] ? row[1] : "0");
            item["messages"] = std::stoi(row[2] ? row[2] : "0");
            item["last_published"] = row[3] ? row[3] : "";
            rows.append(item);
        }
        mysql_free_result(res);
        return rows;
    }

    Json::Value topicMessages(const std::string& topic_name, unsigned int limit) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec(("SELECT id,message_body,publisher_info,published_at FROM topic_messages WHERE topic_name=" +
              quote(topic_name) + " ORDER BY id DESC LIMIT " + std::to_string(std::min(limit, 100u))).c_str());
        MYSQL_RES* res = mysql_store_result(db_);
        if (!res) throw std::runtime_error(mysql_error(db_));
        Json::Value rows(Json::arrayValue);
        MYSQL_ROW row;
        while ((row = mysql_fetch_row(res))) {
            Json::Value item(Json::objectValue);
            item["id"] = Json::UInt64(std::stoull(row[0]));
            item["message"] = row[1];
            item["publisher"] = row[2];
            item["published_at"] = row[3];
            rows.append(item);
        }
        mysql_free_result(res);
        return rows;
    }

    Json::Value topicEvents(unsigned int limit) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        exec(("SELECT id,topic_name,event_type,event_data,created_at FROM topic_events ORDER BY id DESC LIMIT " +
              std::to_string(std::min(limit, 100u))).c_str());
        MYSQL_RES* res = mysql_store_result(db_);
        if (!res) throw std::runtime_error(mysql_error(db_));
        Json::Value rows(Json::arrayValue);
        MYSQL_ROW row;
        while ((row = mysql_fetch_row(res))) {
            Json::Value item(Json::objectValue);
            item["id"] = Json::UInt64(std::stoull(row[0]));
            item["topic"] = row[1];
            item["type"] = row[2];
            item["data"] = row[3] ? row[3] : "";
            item["created_at"] = row[4];
            rows.append(item);
        }
        mysql_free_result(res);
        return rows;
    }

    bool recordBenchmark(const Json::Value& report) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!has_extra_tables_) {
            Json::Value entry = report;
            entry["id"] = Json::UInt64(++fallback_bench_id_);
            fallback_benchmarks_.insert(fallback_benchmarks_.begin(), entry);
            if (fallback_benchmarks_.size() > 50) fallback_benchmarks_.pop_back();
            return true;
        }
        try {
            Json::StreamWriterBuilder writer;
            writer["indentation"] = "";
            std::string dist = report.isMember("distribution") ? Json::writeString(writer, report["distribution"]) : "{}";
            std::ostringstream sql;
            sql << "INSERT INTO benchmark_experiments("
                << "experiment_name,method_name,call_type,routing_strategy,"
                << "concurrency,total_requests,succeeded_requests,failed_requests,"
                << "qps,avg_ms,min_ms,max_ms,p50_ms,p90_ms,p95_ms,p99_ms,distribution_json) VALUES("
                << quote(report.get("experiment_name", "").asString().substr(0, 128)) << ","
                << quote(report.get("method", "").asString().substr(0, 128)) << ","
                << quote(report.get("callType", "sync").asString()) << ","
                << quote(report.get("routing", "round_robin").asString()) << ","
                << report.get("concurrency", 1).asUInt() << ","
                << report.get("total_requests", 0).asUInt() << ","
                << report.get("succeeded", 0).asUInt() << ","
                << report.get("failed", 0).asUInt() << ","
                << report.get("qps", 0.0).asDouble() << ","
                << report.get("avg_ms", 0.0).asDouble() << ","
                << report.get("min_ms", 0.0).asDouble() << ","
                << report.get("max_ms", 0.0).asDouble() << ","
                << report.get("p50_ms", 0.0).asDouble() << ","
                << report.get("p90_ms", 0.0).asDouble() << ","
                << report.get("p95_ms", 0.0).asDouble() << ","
                << report.get("p99_ms", 0.0).asDouble() << ","
                << quote(dist) << ")";
            exec(sql.str().c_str());
            return true;
        } catch (...) { return false; }
    }

    Json::Value benchmarkHistory(unsigned int limit) const override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!has_extra_tables_) {
            Json::Value rows(Json::arrayValue);
            for (size_t i = 0; i < fallback_benchmarks_.size() && i < limit; ++i)
                rows.append(fallback_benchmarks_[i]);
            return rows;
        }
        exec(("SELECT id,experiment_name,method_name,call_type,routing_strategy,"
              "concurrency,total_requests,succeeded_requests,failed_requests,"
              "qps,avg_ms,min_ms,max_ms,p50_ms,p90_ms,p95_ms,p99_ms,distribution_json,created_at "
              "FROM benchmark_experiments ORDER BY id DESC LIMIT " + std::to_string(std::min(limit, 100u))).c_str());
        MYSQL_RES* res = mysql_store_result(db_);
        if (!res) throw std::runtime_error(mysql_error(db_));
        Json::Value rows(Json::arrayValue);
        MYSQL_ROW row;
        Json::CharReaderBuilder reader;
        while ((row = mysql_fetch_row(res))) {
            Json::Value item(Json::objectValue);
            item["id"] = Json::UInt64(std::stoull(row[0]));
            item["experiment_name"] = row[1] ? row[1] : "";
            item["method"] = row[2];
            item["callType"] = row[3];
            item["routing"] = row[4];
            item["concurrency"] = std::stoi(row[5]);
            int total_req = std::stoi(row[6]);
            int succ_req = std::stoi(row[7]);
            item["total_requests"] = total_req;
            item["succeeded"] = succ_req;
            item["failed"] = std::stoi(row[8]);
            item["success_rate"] = total_req > 0 ? (100.0 * succ_req / total_req) : 0.0;
            item["qps"] = std::stod(row[9]);
            item["avg_ms"] = std::stod(row[10]);
            item["min_ms"] = std::stod(row[11]);
            item["max_ms"] = std::stod(row[12]);
            item["p50_ms"] = std::stod(row[13]);
            item["p90_ms"] = std::stod(row[14]);
            item["p95_ms"] = std::stod(row[15]);
            item["p99_ms"] = std::stod(row[16]);
            Json::Value dist(Json::objectValue);
            if (row[17]) {
                std::istringstream s(row[17]);
                std::string errs;
                Json::parseFromStream(reader, s, &dist, &errs);
            }
            item["distribution"] = dist;
            item["created_at"] = row[18] ? row[18] : "";
            rows.append(item);
        }
        mysql_free_result(res);
        return rows;
    }

    bool recordRoutingFeedback(const std::string& method, const Address& host,
                               double avg_latency_ms, double failure_rate,
                               uint32_t consecutive_failures, uint32_t inflight_count,
                               const std::string& node_state, uint64_t total_calls,
                               int64_t last_feedback_age_ms) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!has_extra_tables_) return true;
        try {
            std::ostringstream sql;
            sql << "INSERT INTO routing_feedback_snapshots("
                << "method_name,host_ip,host_port,avg_latency_ms,failure_rate,"
                << "consecutive_failures,inflight_count,node_state,total_calls,last_feedback_age_ms) VALUES("
                << quote(method.substr(0, 128)) << "," << quote(host.first) << "," << host.second << ","
                << avg_latency_ms << "," << failure_rate << "," << consecutive_failures << ","
                << inflight_count << "," << quote(node_state) << "," << total_calls << ","
                << last_feedback_age_ms << ")";
            exec(sql.str().c_str());
            return true;
        } catch (...) { return false; }
    }

private:
    void initExtraTables() {
        try {
            if (!mysql_query(db_, "SELECT id FROM benchmark_experiments LIMIT 0")) {
                if (auto* r = mysql_store_result(db_)) mysql_free_result(r);
            } else {
                exec("CREATE TABLE IF NOT EXISTS benchmark_experiments ("
                     "id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,"
                     "experiment_name VARCHAR(128) NOT NULL DEFAULT '',"
                     "method_name VARCHAR(128) NOT NULL,"
                     "call_type ENUM('sync','future','callback') NOT NULL DEFAULT 'sync',"
                     "routing_strategy ENUM('round_robin','random','least_used','adaptive') NOT NULL,"
                     "concurrency INT UNSIGNED NOT NULL,"
                     "total_requests INT UNSIGNED NOT NULL,"
                     "succeeded_requests INT UNSIGNED NOT NULL,"
                     "failed_requests INT UNSIGNED NOT NULL,"
                     "qps DOUBLE NOT NULL,avg_ms DOUBLE NOT NULL,min_ms DOUBLE NOT NULL,max_ms DOUBLE NOT NULL,"
                     "p50_ms DOUBLE NOT NULL,p90_ms DOUBLE NOT NULL,p95_ms DOUBLE NOT NULL,p99_ms DOUBLE NOT NULL,"
                     "distribution_json JSON NULL,"
                     "created_at TIMESTAMP(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),"
                     "INDEX idx_bench_created(id),INDEX idx_bench_strategy(routing_strategy,id)"
                     ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4");
            }
            if (!mysql_query(db_, "SELECT id FROM routing_feedback_snapshots LIMIT 0")) {
                if (auto* r = mysql_store_result(db_)) mysql_free_result(r);
            } else {
                exec("CREATE TABLE IF NOT EXISTS routing_feedback_snapshots ("
                     "id BIGINT UNSIGNED NOT NULL AUTO_INCREMENT PRIMARY KEY,"
                     "method_name VARCHAR(128) NOT NULL,host_ip VARCHAR(45) NOT NULL,host_port INT UNSIGNED NOT NULL,"
                     "avg_latency_ms DOUBLE NOT NULL,failure_rate DOUBLE NOT NULL,"
                     "consecutive_failures INT UNSIGNED NOT NULL,inflight_count INT UNSIGNED NOT NULL,"
                     "node_state ENUM('healthy','pending_probe','cooling_down','probing') NOT NULL DEFAULT 'healthy',"
                     "total_calls BIGINT UNSIGNED NOT NULL DEFAULT 0,last_feedback_age_ms BIGINT NOT NULL DEFAULT -1,"
                     "captured_at TIMESTAMP(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),"
                     "INDEX idx_feedback_method_time(method_name,id)"
                     ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4");
            }
            has_extra_tables_ = true;
        } catch (...) {
            has_extra_tables_ = false;
        }
    }
    std::string quote(const std::string& value) const {
        std::string escaped(value.size() * 2 + 1, '\0');
        const auto size = mysql_real_escape_string(db_, escaped.data(), value.data(), value.size());
        escaped.resize(size);
        return "'" + escaped + "'";
    }
    void exec(const char* sql) const {
        if (mysql_query(db_, sql)) throw std::runtime_error(mysql_error(db_));
    }
    void executeUpdate(const char* sql, const std::string& method, const Address& host) {
        MYSQL_STMT* stmt = mysql_stmt_init(db_);
        if (!stmt) throw std::runtime_error(mysql_error(db_));
        try {
            if (mysql_stmt_prepare(stmt, sql, static_cast<unsigned long>(std::char_traits<char>::length(sql))))
                throw std::runtime_error(mysql_stmt_error(stmt));
            unsigned long method_len = static_cast<unsigned long>(method.size());
            unsigned long host_len = static_cast<unsigned long>(host.first.size());
            unsigned int port = static_cast<unsigned int>(host.second);
            MYSQL_BIND binds[3]{};
            binds[0].buffer_type = MYSQL_TYPE_STRING;
            binds[0].buffer = const_cast<char*>(method.data());
            binds[0].buffer_length = method_len;
            binds[0].length = &method_len;
            binds[1].buffer_type = MYSQL_TYPE_STRING;
            binds[1].buffer = const_cast<char*>(host.first.data());
            binds[1].buffer_length = host_len;
            binds[1].length = &host_len;
            binds[2].buffer_type = MYSQL_TYPE_LONG;
            binds[2].buffer = &port;
            binds[2].is_unsigned = true;
            if (mysql_stmt_bind_param(stmt, binds) || mysql_stmt_execute(stmt))
                throw std::runtime_error(mysql_stmt_error(stmt));
        } catch (...) {
            mysql_stmt_close(stmt);
            throw;
        }
        mysql_stmt_close(stmt);
    }
    mutable std::mutex mutex_;
    MYSQL* db_ = nullptr;
    bool has_extra_tables_ = false;
    std::vector<Json::Value> fallback_benchmarks_;
    uint64_t fallback_bench_id_ = 0;
};
} // namespace myrpc::database
