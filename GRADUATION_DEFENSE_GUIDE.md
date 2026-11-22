# ServiceBus RPC 分布式服务总线 — 毕业设计速通与答辩指南

> 本手册专为论文撰写与现场答辩准备，帮助你快速捡起后端设计细节、熟悉可视化控制台操作，并提供可直接参考的答辩演示动线与评委提问话术。

---

## 一、 一键启动与日常检查

### 1. 开启 MySQL（强烈建议答辩前先执行，满足 11 张表持久化）
```bash
sudo service mysql start
```
验证数据库表是否全部就绪（应包含 **11 张表**）：
```bash
mysql -u service_bus_rpc service_bus_rpc -e "SHOW TABLES;"
```
> 若首次运行需要补全最新 2 张压测/选路实验表，执行：
> `mysql -u service_bus_rpc service_bus_rpc < source/database/extra_tables.sql`

### 2. 一键启动全套分布式集群
```bash
cd /home/zmh/service-bus-rpc
bash scripts/start_all.sh
```
启动内容包含（共 9 个独立进程）：
- 注册中心 `RegisterServer`（TCP `8081`） + Web 控制台与压测引擎（HTTP `8082`）
- 4 个分布式 RPC 服务节点（`8083`、`8084`、`8085`、`8086`），涵盖 13 个方法（含 `get_user_info`、`calc_order_price`、`check_inventory` 真实微服务方法及多副本容灾）
- 主题发布订阅中心 `TopicServer`（TCP `18086` + 实时控制端口 `18087`）
- 3 个订阅客户端（`Client-1 :19001`、`Client-2 :19002`、`Client-3 :19003`）

打开浏览器访问：**`http://127.0.0.1:8082/`**

### 3. 一键停止所有演示进程 & 动态启停备用节点
```bash
bash scripts/stop_all.sh
```
集群默认启动 `8083 ~ 8086`（4 个在线节点），并预留 `8087 ~ 8090`（4 个备用扩容节点）。答辩现场既可以**直接在网页「系统总览 / 服务注册与发现」点击“上线/下线”按钮**，也可以在终端使用命令动态演示扩缩容：
```bash
bash scripts/node_ctl.sh list         # 查看 8083..8090 节点在线/备用状态
bash scripts/node_ctl.sh start 8087   # 动态上线备用节点 :8087
bash scripts/node_ctl.sh stop 8085    # 动态下线节点 :8085
```

---

## 二、 系统架构与后端核心文件速览（应对源码提问）

1. **网络传输与协议层（`source/common/`）**
   - [abstract.hpp](source/common/abstract.hpp)：定义 `BaseMessage`、`BaseBuffer`、`BaseProtocol`、`BaseConnection`、`BaseServer`、`BaseClient` 六大抽象基类，彻底解耦网络库。
   - [net.hpp](source/common/net.hpp)：基于 **Muduo（Reactor 多线程事件循环）** 实现非阻塞网络 IO；`LVProtocal` 采用 `|--total_len--|--mtype--|--idlen--|--id--|--body--|` 定长头+变长体二进制帧，彻底解决 TCP 粘包/半包问题。
   - [dispatcher.hpp](source/common/dispatcher.hpp)：利用**类型擦除（`CallBack` 基类 + `CallBackT<MType>` 模板派生类）**实现同构容器统一派发异构消息。
2. **客户端与创新选路算法（`source/client/`）**
   - [requestor.hpp](source/client/requestor.hpp)：通过 `UuId` 请求 ID 映射表 + `std::promise`/`std::future`，将异步网络通信适配为**同步阻塞（Sync）、异步延迟获取（Future）、回调驱动（Callback）**三种调用范式。
   - [rpc_registry.hpp](source/client/rpc_registry.hpp)：**服务发现与负载均衡核心**。新增创新点 `RoutingStrategy::Adaptive`（详见第三章）。
   - [rpc_client.hpp](source/client/rpc_client.hpp)：维护线程安全的 TCP 长连接池 `_rpc_client_pool`，并在每次 RPC 调用前后精确采集延迟、成功率与在途请求数反馈。
3. **服务端集群（`source/server/`）**
   - [rpc_router.hpp](source/server/rpc_router.hpp)：基于 `VType` 强类型系统执行参数与返回值类型校验。
   - [rpc_registry.hpp](source/server/rpc_registry.hpp)：`PDManager` 维护活连接、服务上下线广播推送（`SERVICE_ONLINE`/`SERVICE_OFFLINE`）以及 **30 秒心跳保活、90 秒超时自动剔除**。
   - [rpc_topic.hpp](source/server/rpc_topic.hpp)：`TopicManager` 维护 Topic 与 Subscriber 的多对多双向映射，支持主题创建、删除、订阅、退订、广播及断线清理。

---

## 三、 核心创新点：基于调用反馈的客户端自适应选路算法

### 1. 设计思想
传统 RPC 框架中，注册中心只负责返回可用节点列表，客户端通常采用简单轮询（RoundRobin）或随机（Random）分发请求，**无法感知某台服务节点出现的隐性慢查询（高延迟）或局部故障**。

本框架在客户端 [source/client/rpc_registry.hpp](source/client/rpc_registry.hpp) 的 `MethodHost` 中，按 **`(方法名, 节点地址)`** 维度在本地维护 **五项实时调用反馈指标**：
1. **近期平均延迟（`avg_latency_ms`）**：基于滑动窗口（最近 20 次请求）统计节点响应速度；
2. **近期失败率（`failure_rate`）**：滑动窗口内失败请求占比；
3. **连续失败次数（`consecutive_failures`）**：快速识别持续宕机或报错的异常节点；
4. **在途请求数（`inflight`）**：请求发出前原子加 1、响应/异常结束时减 1，衡量节点瞬时并发压力；
5. **最新反馈时间（`last_feedback_age_ms`）**：判断反馈样本是否过期（超过 30 秒未更新）。

### 2. 综合代价打分与异常节点限频探测恢复
- **健康节点打分选路**：
  `Score = avg_latency_ms * (1 + failure_rate * 8.0) * (1 + inflight * 0.35)`
  综合考虑“响应快 + 报错少 + 当前不拥挤”，每次选择综合代价最低的节点。
- **异常隔离与限频探测状态机（`NodeHealthState`）**：
  - 当连续失败 `>= 3` 次或近期失败率 `>= 50%`，节点转入 **`CoolingDown（冷却隔离）`**，避开大部分业务流量；
  - 当反馈过期（> 30s），节点标记为 **`PendingProbe（待探测）`**；
  - 冷却期（初始 2s，探测失败指数退避至最大 16s）过后，仅放行 **1 个并发请求** 进入 **`Probing（限量探测）`**，避免大量并发同时冲击故障节点引发“探测风暴”；
  - 探测成功立即清理历史失败窗口并恢复 **`Healthy（健康）`** 重新参与选路。

---

## 四、 数据库表结构总览（共 11 张 MySQL 表）

| 序号 | 表名 | 所属模块 | 核心用途 |
| :---: | :--- | :--- | :--- |
| 1 | `service_providers` | 服务注册中心 | 记录服务方法与提供者节点地址及最近在线状态 |
| 2 | `rpc_methods` | 元数据契约 | 存储 RPC 方法名及其 JSON Schema 参数契约 |
| 3 | `rpc_parameters` | 元数据契约 | 存储每个 RPC 方法的参数名称、顺序与 `VType` 类型 |
| 4 | `rpc_call_records` | RPC 调试监控 | 持久化控制台发起的每次 RPC 调用耗时、节点与结果 |
| 5 | `provider_events` | 服务治理审计 | 按时间线记录节点每次上线与下线事件 |
| 6 | `topics` | 主题中心 | 存储创建的主题名称及软删除标记 |
| 7 | `topic_messages` | 主题中心 | 持久化向各个主题广播发布的历史消息 |
| 8 | `topic_subscriptions` | 主题中心 | 记录客户端订阅与取消订阅历史关系 |
| 9 | `topic_events` | 主题中心 | 记录创建、删除、订阅、发布等全链路事件 |
| 10 | `benchmark_experiments` | **高并发压测** | 持久化压测与多策略对照实验的 QPS、P50/P90/P99 等指标 |
| 11 | `routing_feedback_snapshots` | **自适应选路创新点** | 持久化客户端采集的各节点五项调用反馈与健康状态机快照 |

---

## 五、 答辩现场 5 分钟演示脚本

1. **【第 1 分钟：系统总览、2D/3D 拓扑与动态扩缩容】**
   - 打开「系统总览与拓扑」页面，展示白底科研风 **2D 专业卡片架构拓扑**（清晰呈现注册中心 8081、在线 RPC 集群、备用节点、TopicServer 18086 及 3 个客户端）；
   - 点击右上角切换 **「3D 立体旋转拓扑」**，鼠标拖拽 360° 旋转并缩放，展示三维立体分层与发光数据粒子动画；
   - 点击下方快捷键上线备用节点 **`:8087`**（或终端执行 `bash scripts/node_ctl.sh start 8087`），拓扑图 3 秒内自动长出新节点。
2. **【第 2 分钟：服务发现与微服务 RPC 调用】**
   - 切到「服务注册与发现」，展示多副本集群、90s 心跳剩余 TTL 进度条及持久化上下线事件；
   - 切到「RPC 调用调试台」，选择 `calc_order_price`（订单计价微服务），演示 Sync / Future / Callback 调用返回 JSON 结果，再演示批量调用节点分布条形图。
3. **【第 3 分钟：主题发布订阅同屏广播】**
   - 切到「主题发布订阅」，点击【+ 创建主题】创建 `order_events`；
   - 在下方同屏卡片中，点亮 `Client-1` 和 `Client-2` 的 `order_events` 标签完成订阅，`Client-3` 保持不订阅；
   - 点击【广播发布消息】，评委可同屏看到前两个客户端瞬间收到消息、第三个不收，直观展示 Pub/Sub 解耦。
4. **【第 4~5 分钟：高并发持续高压 & 创新点对照实验（高潮）】**
   - 切到「高并发与自适应选路」页面；
   - 先用 **「32线程 × 持续10秒」** 或 **「64线程 × 30000次」** 展示本系统在 Muduo 多线程 Reactor 下的真实高压吞吐（可达 **30,000+ QPS，P99 < 2ms**），同时展示 **200ms 实时采样 QPS / 延迟时序曲线**；
   - 接着在上方“节点延迟与故障注入”区，将 `127.0.0.1:8085` 设为 **慢节点 (+35ms)** 或 **高故障 (80%失败)**；
   - 点击 **【★ 一键运行四策略公平对照实验】**（每策略前自动重置客户端反馈基线）：
     * 展示 **白底科研三联图（QPS 吞吐对比、Avg/P99 延迟对比、0~100% 成功率对比）**，直观证明 **自适应选路（Adaptive）** 相比传统轮询/随机/最少调用在异常节点下具备压倒性的吞吐、延迟与成功率优势！
   - 下滑展示实时更新的**五项调用反馈指标表**，最后点击把 `8085` 恢复为 **正常**，说明其会在冷却间隔后限量探测并自动恢复。

---

## 六、 评委高频追问与参考回答

- **Q1：为什么要用长度-值（LV）二进制协议，而不直接传 JSON？**
  > A：TCP 是面向字节流的传输协议，高并发下必然出现粘包和半包问题。我们在 `net.hpp` 的 `LVProtocal` 中设计了包含总长度、消息类型、ID 长度的定长包头（网络字节序 `htonl`），接收端通过 `canProcessed()` 先探测缓冲区字节数是否足够一条完整报文，再精确截取反序列化，从根本上解决粘包拆包。
- **Q2：你的客户端是如何实现同步、Future 异步、回调三种调用的？**
  > A：底层 Muduo 通信全部是异步事件驱动的。我们在 `Requestor` 中为每条请求生成全局唯一 `UuId`，建立 `msg_id -> ReqDescribe(promise / callback)` 的哈希映射。响应回到网络线程时通过 `msg_id` 精确唤醒对应 `std::promise` 或触发用户回调，从而对上层统一屏蔽底层异步细节。
- **Q3：你的自适应选路算法和普通轮询相比，在什么场景下优势最明显？会带来探测风暴吗？**
  > A：当分布式集群出现局部网络抖动、GC 停顿或慢节点/故障节点时，传统轮询会无差别继续向异常节点派发流量，引发请求堆积甚至雪崩。我们的 `Adaptive` 算法根据本地五项反馈指标（平均延迟、失败率、连续失败次数、在途请求数、反馈时间）动态绕过劣化节点；同时在恢复阶段采用**冷却时间指数退避 + `probe_inflight` 单请求限量探测锁**，确保同一时刻最多只放行 1 个探测包，彻底杜绝探测风暴。
