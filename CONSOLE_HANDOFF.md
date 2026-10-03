# 前端控制台与数据库交接记录（新对话先读）

> 本文以当前源码为准，不以旧 README 为准。用户已实测主题发布订阅界面，反馈**问题很多、暂缓修改**；不要把接口冒烟成功等同于页面验收。本次交接只写文档/注释，不修功能。开始新会话时请先阅读本文，再复现用户遇到的具体问题，**不要未经确认重构原有 `source/client`、`source/server`、`source/common` 链路**。

## 1. 入口、页面与实际数据来源

- `frontend/src/App.vue`：三个导航：服务注册与发现、RPC 调用测试、主题发布订阅。前者每 3 秒从 `/api/discovery`（运行中活连接）、`/api/services`（注册历史）、`/api/health`、`/api/events` 拉数据。表格分别滚动，样式在 `frontend/src/style.css`。
- `frontend/src/RpcTest.vue`：只提供 `/api/discovery` 中主机为 `127.0.0.1` 的方法；从 `/api/methods` 读参数描述，POST `/api/rpc/call` 调用，读 `/api/rpc/history` 展示网页调用历史。同步、Future、回调和轮询/随机/最少累计调用选项最终走 `examples/registry_server.cpp` 注入的**原有 RpcClient**。
- `frontend/src/TopicManagement.vue`：从 `/api/topic-clients` 读取当前可探测到的客户端，不再写死十个客户端；通过 `/api/topic-clients/{port}/{action}` 同源代理读取各客户端订阅/消息并发起主题操作；主题表和事件表分别读 `/api/topics`、`/api/topic-events`。服务端“已连接”仅按是否有客户端连上推断，**不是服务端独立健康检查**。页面目前不能视作验收通过。
- 前端由注册中心 `examples/beast_dashboard.hpp` 托管 `frontend/dist`，默认 `http://127.0.0.1:8082/`；不用为生产静态页面单独启动 Vite。改 Vue 文件后先 `cd frontend && npm run build`。

## 2. 关键后端文件与边界

- `examples/registry_server.cpp`：默认注册 TCP 8081、HTTP 8082；数据库配置见下；注入活服务快照、健康快照和原有 RpcClient 供控制台调用。
- `examples/beast_dashboard.hpp`：静态页面、RPC/服务发现/主题 API；主题客户端读写走 `examples/topic_http.hpp` 代理到本机客户端控制端口。POST 要求 JSON、`X-Service-Bus-Console: 1` 和同源条件；**不是完整鉴权系统**。
- `examples/topic_http.hpp`：发现端口白名单来自启动注册中心时的 `SERVICE_BUS_TOPIC_CLIENT_PORTS`，缺省 `19001,19002,19003`。这里只探测允许的本地端口，不是主题服务器自动向注册中心登记客户端；新增/换端口必须在注册中心配置并重启，否则页面不会显示。
- `examples/topic_server.cpp`：主题 TCP 服务示例；默认按指令使用 18086，`mysql` 参数才尝试 MySQL。`source/server/rpc_topic.hpp` 为原有主题服务端逻辑，`source/client/rpc_topic.hpp` 为客户端请求/回调；数据存储接口在 `source/database/service_store.hpp`，MySQL 实现在 `source/database/mysql_service_store.hpp`。
- `examples/topic_subscriber.cpp`：原有 TopicManager/MuduoClient 连接主题服务；另在 `127.0.0.1:{控制端口}` 开 HTTP 控制端点 `/status`、`/subscriptions`、`/messages` 与 POST `/create-topic`、`/subscribe`、`/unsubscribe`、`/publish`、`/delete-topic`。HTTP 接口用于演示控制台，不是另建一套主题协议；进程内消息/订阅列表退出即丢失。
- `scripts/start_topic_clients.sh`：默认连接主题 18086、控制端口 19001 起、启动 3 个进程；占用端口直接报错，脚本保持前台并在退出时清理本脚本启动的进程。旧 9001–9003 可能仍被其他旧进程使用，不要随意 `pkill`。`scripts/demo_nodes.sh` 启动 RPC 节点 8083–8086，主题服务用 18086 避免撞上 8086。

## 3. 数据库配置（当前环境为 WSL）

- 实例：MySQL，数据库 `service_bus_rpc`，用户 `service_bus_rpc`；现有环境用 `auth_socket` / Unix socket，无密码。`localhost` 和 `127.0.0.1` 在 MySQL C API 下可能分别走 socket 与 TCP，**不要无意把 host 改为 127.0.0.1**。
- 验证服务与权限：`sudo service mysql status`；必要时 `sudo service mysql start`；`mysql -u service_bus_rpc service_bus_rpc -e 'SHOW TABLES;'`。若 `mysqld.sock` 找不到，优先检查 WSL 的 MySQL 服务是否在运行，不要立即重建数据库。
- 启动注册中心的 MySQL 模式：`SERVICE_BUS_DB_NAME=service_bus_rpc SERVICE_BUS_DB_USER=service_bus_rpc ./build/registry_example 8081`；不设置 `SERVICE_BUS_DB_NAME` 时使用 MemoryServiceStore。注册中心 MySQL 初始化失败会报错退出。
- 启动主题服务的 MySQL 模式：`./build/topic_server 18086 mysql`；参数不带 `mysql` 则用内存模式。主题服务 MySQL 连接失败**会输出错误并回退内存模式**，测试前必须看启动日志；它和注册中心各自持有独立的 MySQL 连接或独立的内存存储，不共享内存数据。
- 表：RPC/注册侧 `service_providers`、`provider_events`、`rpc_methods`、`rpc_parameters`、`rpc_call_records`；主题侧 `topics`、`topic_messages`、`topic_subscriptions`、`topic_events`，主题表 SQL 在 `scripts/create_topic_tables.sql`。当前环境曾通过 `SHOW TABLES` 确认这些表存在；重装环境后先核查表结构、账户认证方式，再决定是否初始化，避免覆盖数据。

## 4. 下次复现的最短操作（每条启动命令各占一个终端，保持运行）

```bash
cd /home/zmh/service-bus-rpc
cmake --build build -j2
(cd frontend && npm run build)
# 终端 A：注册中心 + 静态页面 / API
SERVICE_BUS_DB_NAME=service_bus_rpc SERVICE_BUS_DB_USER=service_bus_rpc ./build/registry_example 8081
# 终端 B：RPC 示例节点；脚本若无可执行权限须用 bash
bash scripts/demo_nodes.sh
# 终端 C：主题服务（注意看 MySQL 成功还是回退内存）
./build/topic_server 18086 mysql
# 终端 D：主题客户端；需等主题服务启动
./scripts/start_topic_clients.sh
```

打开 `http://127.0.0.1:8082/`。检查端口 `ss -ltnp | grep -E ':(808[1-6]|18086|1900[1-3]) '`；快捷核对 `curl http://127.0.0.1:8082/api/discovery`、`curl http://127.0.0.1:8082/api/topic-clients`、`curl http://127.0.0.1:8082/api/topics`。若更换客户端端口，**注册中心启动前**设置 `SERVICE_BUS_TOPIC_CLIENT_PORTS=端口1,端口2,...`。退出时在各终端 Ctrl+C，勿误杀非本次启动的进程。

## 5. 真实进度与待排查事项（勿写成“已解决”）

- 先前代码构建、`ctest`、Vite 构建通过；接口级冒烟曾看到 RPC `add(2,3)=5` 与 3 个在线主题客户端。**用户亲自测试主题页面后明确反馈“问题实在太多”，尚未提供逐项现象，页面整体未验收。** 新对话先索取：操作步骤、界面截图、浏览器 Network/Console、四个进程日志及上述三个 API 输出。
- 特别核对：主题表 `/api/topics` 与事件 `/api/topic-events` 来自**注册中心自己的 store**，主题创建/发布由**主题服务自己的 store** 执行；两边必须连接同一 MySQL，使用任一内存模式时页面可能出现主题创建成功却列表为空。MySQL 中虽留有历史记录，主题服务端的 `_topics` 是进程内状态；重启后是否恢复主题及订阅需单独排查，不能默认持久化即恢复。
- `/api/topic-clients` 是端口探测，不是主动注册；客户端停掉后应从列表消失。客户端 `/status` 的 `connected` 指向主题 TCP 连接，不是 HTTP 在线的同义词。旧的 9001–9003 进程与新默认端口不同，不能混为一组。
- 需继续验证跨客户端订阅数、订阅取消/断线清理、创建/删除/发布错误返回、消息与事件刷新、切换客户端时消息残留、滚动布局，以及主题页面实际交互。服务发现/RPC 页面也应回归测试，不能由接口冒烟推断 UI 正常。
- 不要先凭旧 README 或原先对话中“已解决”的表述判断现状；先复现、区分浏览器呈现/HTTP 代理/原有主题协议/MySQL 存储哪一层出了问题，取得用户同意后再改功能。

## 6. 原有后端框架：按实际调用链阅读

- `source/common/abstract.hpp` 定义消息、缓冲区、协议、连接、客户端/服务端抽象及回调类型；`fields.hpp` 定义消息类型/操作类型，`message.hpp` 实现 RPC、服务、主题请求响应；`net.hpp` 用 Muduo 实现连接、收发和协议编解码。`dispatcher.hpp` 按 `MsgType` 将解码后的消息派发给注册的处理器；`detail.hpp` 提供日志初始化、JSON 与 ID 工具。
- `source/client/requestor.hpp` 按消息 ID 关联请求与响应；`rpc_caller.hpp` 封装同步结果、Future、回调三种 RPC 调用；`rpc_registry.hpp` 的 `Provider` 发送注册请求、`Discoverer` 缓存方法对应的主机并选路；`rpc_topic.hpp` 的 `TopicManager` 发起主题操作并处理推送。`rpc_client.hpp` 将这些组件接入 MuduoClient：`RegistryClient` 注册/心跳、`DiscoveryClient` 查询/更新主机、`RpcClient` 直连或发现后调用并复用连接、`TopicClient` 处理主题连接。
- `source/server/rpc_router.hpp` 将 `RpcRequest` 分配给已注册的服务实现；`rpc_registry.hpp` 的 `ProviderManager`/`PDManager` 管理注册、发现、断连、通知和心跳；`rpc_topic.hpp` 的 `TopicManager` 维护进程内主题/订阅连接及消息推送。`rpc_server.hpp` 分别封装 `RpcServer`、`RegisterServer`、`TopicServer`：MuduoServer 收消息，经 Dispatcher 转交对应管理器。
- `source/database/service_store.hpp` 的 `ServiceStore` 是注册历史、方法元数据、网页调用记录与主题记录的存储接口；`MemoryServiceStore` 仅保存部分 RPC 元数据，主题虚方法默认不真正持久化；`mysql_service_store.hpp` 实现同步串行的 MySQL 存储。`source/metrics/collector.hpp` 提供 RPC 指标收集接口；数据库历史与当前活连接**不是同一份状态**。

典型路径：RPC 服务 `RpcServer::registryMethod` → `RegistryClient` → 注册中心 `RegisterServer`/`PDManager`；调用方 `RpcClient` → `DiscoveryClient`/`Discoverer` → 选定提供者的 `RpcServer`/`RpcRouter`。主题页 HTTP 请求 → 注册中心 Beast 同源代理 → `topic_subscriber` 控制端点 → 原有客户端 `TopicManager`/MuduoClient → `TopicServer`/服务端 `TopicManager`；Beast 不替换框架的主题 TCP 协议。

## 7. 当前版本相对原 README 的变化与阅读顺序

- `source/client/rpc_registry.hpp` 新增 `RoutingStrategy`：RoundRobin、Random、LeastUsed。LeastUsed 是**本客户端缓存里的累计选择次数**，不是服务端实时最少连接或全局负载；`rpc_client.hpp` 三种调用签名都可传入策略与所选地址，默认仍为轮询。
- `source/client/rpc_client.hpp` 的注册客户端定期发送 30 秒心跳；`source/server/rpc_registry.hpp` 维护活连接及 `HealthMap` 状态记录，`source/server/rpc_server.hpp` 定期检查、90 秒未收到心跳剔除。数据库历史不用于直接恢复在线节点；断线及重启语义以当前实现为准。
- `source/database/service_store.hpp` / `mysql_service_store.hpp` 扩展主题记录接口与 MySQL 表检查；`source/server/rpc_topic.hpp` 调用存储接口，但当前服务端主题/连接仍在内存中，持久化记录不代表自动恢复订阅。两个服务进程需要共同使用同一个 MySQL 才能让主题页面读取对应数据。
- 控制台实现集中在 `examples/beast_dashboard.hpp`，旧 `examples/dashboard_rpc.hpp` 已移除；新增 `examples/topic_http.hpp`、`topic_server.cpp`、`topic_subscriber.cpp`、`frontend/src/TopicManagement.vue` 与启动脚本。`CMakeLists.txt` 中 `topic_server` / `topic_subscriber` 当前仅在启用测试且发现 MySQL 客户端库时构建；不代表运行时必须使用数据库。
- 阅读顺序：本文件记录当前环境与**未验收问题**；`README.md` 的原框架设计章节可用于理解概念，但项目结构、端口、控制台 API、主题接入和测试结论以**源码及本文件**核实。不要将本文或旧 README 的演示步骤误当作页面验收结果。

本次文档/注释工作不修改业务逻辑；主题页面的问题仍待用户提供具体现象后单独排查。
