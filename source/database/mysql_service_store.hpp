#pragma once
// MySQL 同步串行 ServiceStore：构造时检查 RPC/主题表并重置遗留在线标记。
// 记录主题操作不代表重启后自动恢复 TCP 订阅；迁移/认证/跨进程数据边界见 CONSOLE_HANDOFF.md。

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
                      const std::string& password, const std::string& database) {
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
            exec("UPDATE service_providers SET status='offline' WHERE status='online'");
            exec("SELECT id FROM topics LIMIT 0");
            check = mysql_store_result(db_);
            if (!check) throw std::runtime_error(mysql_error(db_));
            mysql_free_result(check);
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
            exec(("INSERT INTO topics(topic_name) VALUES(" + quote(topic_name) + ")").c_str());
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

private:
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
};
} // namespace myrpc::database
