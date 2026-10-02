#pragma once
#include "service_store.hpp"
#include <mysql/mysql.h>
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
            exec("UPDATE service_providers SET status='offline' WHERE status='online'");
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
    }
    void markOffline(const std::string& method, const Address& host) override {
        std::lock_guard<std::mutex> lock(mutex_);
        executeUpdate("UPDATE service_providers SET status='offline' "
                      "WHERE service_name=? AND host_ip=? AND host_port=?", method, host);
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
private:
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
