cmake_minimum_required(VERSION 3.16)
# 头文件框架与示例/测试目标：MySQL 为可选编译依赖；主题示例目前置于 BUILD_TESTING 分支。
# 部署及原有后端框架调用链见 CONSOLE_HANDOFF.md，旧 README 的主题接入说明已过时。

project(service_bus_rpc LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)
find_path(MUDUO_INCLUDE_DIR muduo/net/TcpServer.h)
find_library(MUDUO_NET_LIBRARY muduo_net)
find_library(MUDUO_BASE_LIBRARY muduo_base)
find_path(JSONCPP_INCLUDE_DIR jsoncpp/json/json.h)
find_library(JSONCPP_LIBRARY jsoncpp)
if(NOT MUDUO_INCLUDE_DIR OR NOT MUDUO_NET_LIBRARY OR NOT MUDUO_BASE_LIBRARY)
    message(FATAL_ERROR "Muduo headers and libraries are required; set CMAKE_PREFIX_PATH or MUDUO_INCLUDE_DIR / MUDUO_NET_LIBRARY / MUDUO_BASE_LIBRARY")
endif()
if(NOT JSONCPP_INCLUDE_DIR OR NOT JSONCPP_LIBRARY)
    message(FATAL_ERROR "JsonCpp headers and library are required")
endif()

add_library(service_bus_rpc INTERFACE)
target_include_directories(service_bus_rpc INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR} ${MUDUO_INCLUDE_DIR} ${JSONCPP_INCLUDE_DIR})
target_link_libraries(service_bus_rpc INTERFACE
    ${MUDUO_NET_LIBRARY} ${MUDUO_BASE_LIBRARY} ${JSONCPP_LIBRARY} Threads::Threads)

add_executable(rpc_example examples/rpc_server.cpp)
target_link_libraries(rpc_example PRIVATE service_bus_rpc)
add_executable(demo_services examples/demo_services.cpp)
target_link_libraries(demo_services PRIVATE service_bus_rpc)
add_executable(rpc_client_example examples/rpc_client.cpp)
target_link_libraries(rpc_client_example PRIVATE service_bus_rpc)

# Vue 生产构建产物由 npm 生成，不提交 dist；运行时从此目录读取。
set(SERVICE_BUS_FRONTEND_DIST "${CMAKE_CURRENT_SOURCE_DIR}/frontend/dist")

find_path(MYSQL_INCLUDE_DIR mysql/mysql.h)
find_library(MYSQL_CLIENT_LIBRARY mysqlclient)
if(MYSQL_INCLUDE_DIR AND MYSQL_CLIENT_LIBRARY)
    add_executable(registry_example examples/registry_server.cpp)
    target_compile_definitions(registry_example PRIVATE SERVICE_BUS_HAS_MYSQL)
    target_include_directories(registry_example PRIVATE ${MYSQL_INCLUDE_DIR})
    target_link_libraries(registry_example PRIVATE service_bus_rpc ${MYSQL_CLIENT_LIBRARY} Boost::system)
else()
    add_executable(registry_example examples/registry_server.cpp)
    target_link_libraries(registry_example PRIVATE service_bus_rpc Boost::system)
    message(STATUS "MySQL client missing: registry_example will run in memory-only mode")
endif()
target_compile_definitions(registry_example PRIVATE SERVICE_BUS_FRONTEND_DIST="${SERVICE_BUS_FRONTEND_DIST}")


include(CTest)
if(BUILD_TESTING)
    add_executable(core_smoke tests/core_smoke.cpp)
    target_link_libraries(core_smoke PRIVATE service_bus_rpc)
    add_test(NAME core_smoke COMMAND core_smoke)
    add_executable(dashboard_smoke tests/dashboard_smoke.cpp)
    target_link_libraries(dashboard_smoke PRIVATE service_bus_rpc Boost::system)
    add_test(NAME dashboard_smoke COMMAND dashboard_smoke)
    add_executable(registry_client_smoke tests/registry_client_smoke.cpp)
    target_link_libraries(registry_client_smoke PRIVATE service_bus_rpc)
    # 手动集成测试，需独立运行注册中心。
    if(MYSQL_INCLUDE_DIR AND MYSQL_CLIENT_LIBRARY)
        add_executable(mysql_smoke tests/mysql_smoke.cpp)
        target_include_directories(mysql_smoke PRIVATE ${MYSQL_INCLUDE_DIR})
        target_link_libraries(mysql_smoke PRIVATE service_bus_rpc ${MYSQL_CLIENT_LIBRARY})
        # 集成测试需要本地数据库和 auth_socket 账号，手动运行，不加入默认 ctest。

        add_executable(topic_server examples/topic_server.cpp)
        target_include_directories(topic_server PRIVATE ${MYSQL_INCLUDE_DIR})
        target_link_libraries(topic_server PRIVATE service_bus_rpc ${MYSQL_CLIENT_LIBRARY})

        add_executable(topic_subscriber examples/topic_subscriber.cpp)
        target_include_directories(topic_subscriber PRIVATE ${MYSQL_INCLUDE_DIR})
        target_link_libraries(topic_subscriber PRIVATE service_bus_rpc ${MYSQL_CLIENT_LIBRARY})
    endif()
endif()
