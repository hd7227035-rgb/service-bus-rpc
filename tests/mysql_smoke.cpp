#include "source/database/mysql_service_store.hpp"
#include <algorithm>
#include <iostream>

int main() {
    using namespace myrpc;
    const std::string method = "__service_bus_store_test__";
    const Address host{"127.0.0.1", 19871};
    auto find = [&](const std::vector<database::ServiceRecord>& rows) {
        return std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
            return row.method == method && row.host == host;
        });
    };
    try {
        database::MySQLServiceStore store("localhost", 3306, "service_bus_rpc", "", "service_bus_rpc");
        store.markOnline(method, host);
        auto rows = store.snapshot();
        if (find(rows) == rows.end() || !find(rows)->online) return 1;
        store.markOffline(method, host);
        rows = store.snapshot();
        if (find(rows) == rows.end() || find(rows)->online) return 1;
        std::cout << "MySQL 上线/离线读写通过\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "MySQL 测试失败: " << e.what() << '\n';
        return 1;
    }
}
