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
集群默认启动 `8083 ~ 8086`（4 个在线服务提供端节点），并预留 `8087 ~ 8090`（4 个备用扩容节点）。答辩现场既可以**直接在网页「服务注册与发现 -> 服务节点池动态扩缩容管理」或「系统总览 -> 2D/3D 拓扑节点检查条」点击“上线/下线”按钮**，也可以在终端使用命令动态演示扩缩容：
```bash
bash scripts/node_ctl.sh list         # 查看 8083..8090 节点在线/备用状态
bash scripts/node_ctl.sh start 8087   # 动态上线备用节点 :8087
bash scripts/node_ctl.sh stop 8085    # 动态下线节点 :8085
```

---

## 二、 系统架构与后端核心文件速览（应对源码提问）

1. **网络传输与协议层（`source/common/`）**
   - [abstract.hpp](source/common/abstract.hpp)：定义 `BaseMessage`、`BaseBuffer`、`BaseProtocol`、`BaseConnection`、`BaseServer`、`BaseClient` 六大抽象基类，彻底解耦网络库。
   - [net.hpp](source/common/net.hpp)：基于 **Muduo（Reactor 多线程事件循环）** 实现非阻塞网络 IO；`LVProtocal` 采用 `|--total_len--|--mtype--|--idlen--|--id--|--body--|` 定长头+变长体二进制帧并配置 `kMaxFrameBytes`（64 KiB）帧长越界防御，彻底解决 TCP 粘包/半包及畸形包问题；`MuduoClient::connect()` 具备 2000ms 超时与断线清理，防止连向离线端口时永久阻塞。
   - [dispatcher.hpp](source/common/dispatcher.hpp)：利用**类型擦除（`CallBack` 基类 + `CallBackT<MType>` 模板派生类）**实现同构容器统一派发异构消息。
2. **客户端与创新选路算法（`source/client/`）**
   - [requestor.hpp](source/client/requestor.hpp)：通过 `UuId` 请求 ID 映射表 + `std::promise`/`std::future` 将异步通信适配为 **Sync / Future / Callback** 三种调用范式，并带 `pruneExpired(10000)` 过期请求清理与断连检查。
   - [rpc_caller.hpp](source/client/rpc_caller.hpp)：封装同步、Future、回调及 `callWithRCodeStatus()`，支持精确透传服务端 `RCode` 错误码（区分 `RCODE_INVALID_PARAMS` 与服务故障）。
   - [rpc_registry.hpp](source/client/rpc_registry.hpp)：**服务发现与四策略负载均衡核心**（`RoundRobin` / `Random` / `LeastUsed` / 创新点 `Adaptive`，详见第三章）。
   - [rpc_client.hpp](source/client/rpc_client.hpp)：维护线程安全长连接池 `_rpc_client_pool`；在全策略调用前后旁路采集五项反馈，并支持对 `RCODE_INVALID_PARAMS` 免惩罚节点健康度；压测与控制台通过 `BenchmarkRunner` 维护 `gateway-console` / `order-consumer` / `bench-runner` 三个独立服务调用端实例。
3. **服务端集群、监控与 Pub/Sub（`source/server/` & `source/metrics/`）**
   - [rpc_router.hpp](source/server/rpc_router.hpp)：基于 `VType` 强类型系统执行参数与返回值类型校验，并接入 [collector.hpp](source/metrics/collector.hpp) 实时统计各提供端 60s 滑动窗口 QPS、平均耗时与 P99。
   - [rpc_registry.hpp](source/server/rpc_registry.hpp)：`PDManager` 维护活连接、服务上下线广播推送（`SERVICE_ONLINE`/`SERVICE_OFFLINE`）以及 **30 秒心跳保活、90 秒超时自动剔除**。
   - [rpc_topic.hpp](source/server/rpc_topic.hpp)：`TopicManager` 维护共享 Topic 与订阅者双向映射；`TopicRequest` 新增向后兼容的可选 `actor`（真实发送/订阅方名称留痕）与 `no_local`（遵循 MQTT `No Local`，发布时可选屏蔽当前连接自身回环）。

---

## 三、 核心创新点：基于调用反馈的客户端自适应选路算法

### 1. 设计思想
传统 RPC 框架中，注册中心只负责返回可用节点列表，客户端通常采用简单轮询（RoundRobin）或随机（Random）分发请求，**无法感知某台服务节点出现的隐性慢查询（高延迟）或局部故障**。

本框架在客户端 [source/client/rpc_registry.hpp](source/client/rpc_registry.hpp) 的 `MethodHost` 中，按 **`(方法名, 服务提供端节点)`** 维度本地维护 **五项实时调用反馈指标**（所有选路策略每次调用均旁路采集，`Adaptive` 模式直接消费该状态机，避免切换策略时冷启动）：
1. **EWMA 平滑延迟（`avg_latency_ms`）**：采用指数加权移动平均（`kEwmaAlpha = 0.3`，新样本权重 30%、历史衰减 70%；探测恢复成功时重置为探测实测延迟）；
2. **近期失败率（`failure_rate`）**：基于滑动窗口（`kWindowSize = 20` 次请求）统计节点真实失败占比；
3. **连续失败次数（`consecutive_failures`）**：快速识别持续宕机或报错的异常提供端（客户端参数校验错误 `RCODE_INVALID_PARAMS` 仅释放并发槽位，不惩罚节点健康分）；
4. **在途请求数（`inflight`）**：请求发出前加 1、响应/异常结束时减 1，衡量节点瞬时并发压力；
5. **最新反馈时间（`last_feedback_age_ms`）**：判断反馈样本是否过期（`kFeedbackExpireMs = 30000ms` 未更新则转待探测）。

### 2. 综合代价打分与异常节点限频探测恢复
- **健康节点打分选路**：
  `Score = avg_latency_ms * (1 + failure_rate * 8.0) * (1 + inflight * 0.35)`
  综合考虑“响应快 + 报错少 + 当前不拥挤”，每次选择综合代价最低的节点。
- **异常隔离与限频探测状态机（`NodeHealthState`）**：
  - 当连续失败 `>= 3` 次或近期失败率 `>= 50%`（窗口样本 `>= 5`），节点转入 **`CoolingDown（冷却隔离）`**，避开大部分业务流量；
  - 当反馈过期（> 30s），节点标记为 **`PendingProbe（待探测）`**；
  - 冷却期（初始 `2s`，探测失败指数退避至最大 `16s`）过后，仅放行 **1 个并发请求** 进入 **`Probing（限量探测）`**，并配备 **`kProbeTimeoutMs = 5000ms` 探测锁超时自愈**（防止探测请求丢失导致节点永久卡死）；
  - 探测成功立即清理历史失败窗口并以最新延迟刷新 EWMA，恢复 **`Healthy（健康）`** 重新参与选路。

---

## 四、 数据库表结构总览（共 11 张 MySQL 表）

| 序号 | 表名 | 所属模块 | 核心用途 |
| :---: | :--- | :--- | :--- |
| 1 | `service_providers` | 服务注册中心 | 记录服务方法与服务提供端节点地址及最近在线状态 |
| 2 | `rpc_methods` | 元数据契约 | 存储 RPC 方法名及其 JSON Schema 参数契约 |
| 3 | `rpc_parameters` | 元数据契约 | 存储每个 RPC 方法的参数名称、顺序与 `VType` 类型 |
| 4 | `rpc_call_records` | RPC 调试监控 | 持久化控制台发起的每次 RPC 调用耗时、节点与结果（含精确失败原因） |
| 5 | `provider_events` | 服务治理审计 | 按时间线记录服务提供端节点每次上线与下线事件 |
| 6 | `topics` | 主题中心 | 存储全局公共主题名称及软删除标记 |
| 7 | `topic_messages` | 主题中心 | 持久化向各个主题广播发布的历史消息与真实发送方身份 |
| 8 | `topic_subscriptions` | 主题中心 | 记录客户端订阅与取消订阅历史关系及客户端名称 |
| 9 | `topic_events` | 主题中心 | 记录创建、删除、订阅、发布等全链路事件 |
| 10 | `benchmark_experiments` | **高并发压测** | 持久化压测与多策略对照实验的 QPS、P50/P90/P99 等指标 |
| 11 | `routing_feedback_snapshots` | **自适应选路创新点** | 持久化客户端采集的各节点五项调用反馈与健康状态机快照 |

---

## 五、 答辩现场 5 分钟演示脚本

1. **【第 1 分钟：系统总览、三态拓扑与动态扩缩容】**
   - 打开「系统总览与拓扑」（Google Console 极简白浅蓝风格），展示 **2D 实时拓扑**（双枢纽发散布局清晰呈现多服务调用端、注册中心 8081、服务提供端集群及 TopicServer 18086 生态，支持控制面/数据面过滤与悬停/点击聚焦透视）；
   - 切换 **「3D 立体拓扑」** 拖拽旋转查看双环立体分布与双向数据流光，并切换 **「框架通信原理」** 分步高亮演示 ①~⑤ 全流程；
   - 点击拓扑里的备用节点 **`:8087`**，在底部检查条点击 **【上线节点】**（或终端执行 `bash scripts/node_ctl.sh start 8087`），拓扑图 3 秒内自动点亮新提供端。
2. **【第 2 分钟：服务发现节点池 + 多调用端 RPC 调试】**
   - 切到「服务注册与发现」，展示融合了 **慢节点/故障注入状态、`60s QPS · Avg/P99`、PID 与动态启停** 的节点池管理表、按方法聚合集群视图及 90s 心跳 TTL 进度条；
   - 切到「RPC 调用调试台」，展示在 **多个独立服务调用端（如 `控制台调用端` / `订单业务调用端`）** 间切换调用 `calc_order_price` / `add`，演示批量调用流量分布图；还可顺带演示传入错误类型参数（如 `{"a":"abc","b":30}`）明确报错 **`RCODE_INVALID_PARAMS` 并实时写入历史表且不误伤节点健康分**，以及部分故障节点触发的黄色「部分节点异常」分级告警。
3. **【第 3 分钟：主题发布订阅同屏广播与 No Local 防回环】**
   - 切到「主题发布订阅」，点击右上角 **【+ 创建全局主题】** 创建公共主题 `order_events`；
   - 在下方同屏卡片中，点亮 `Client-1` 和 `Client-2` 的 `order_events` 标签完成订阅，`Client-3` 保持不订阅；
   - 点击 `Client-1` 卡片上的 **【以此端身份发广播 (Client-1)】**（默认勾选 **「屏蔽自身回环 (`No Local`)」** 与「自动附带发送方标识」），评委可同屏看到 **`Client-2` 瞬间收到 `[来自 Client-1]` 广播消息、`Client-1` 不重复收自身回环消息、`Client-3` 不收**，且全局「历史消息」真实记录发送来源。
4. **【第 4~5 分钟：高并发持续高压 & 创新点对照实验（高潮）】**
   - 切到「高并发与自适应选路」页面；
   - 先用 **「32线程 × 持续10秒」** 或 **「64线程 × 30000次」** 展示本系统在 Muduo 多线程 Reactor 下的真实高压吞吐（可达 **25,000~30,000+ QPS，P99 < 2ms**），同时展示 **200ms 实时采样 QPS / 延迟时序曲线**；
   - 接着在上方“节点延迟与故障注入”区，将 `127.0.0.1:8085` 设为 **慢节点 (+35ms)** 或 **高故障 (80%失败)**；
   - 点击 **【★ 一键运行四策略公平对照实验】**（每策略前自动重置当前调用端反馈基线）：
     * 展示 **科研白底三联图（支持一键导出 2× 高清 PNG 与 CSV 实验数据）**，直观证明 **自适应选路（Adaptive）** 相比轮询/随机/最少调用在异常节点下具备显著优势；
     * 点击右侧面板顶部的 **`轮询 (RR)` / `随机 (Random)` / `最少调用 (LU)` / `自适应 (Adaptive)`** 切换按钮，自由回看每个策略各自的 KPI 与 4 张详细图表。
   - 下滑展示按最新活跃反馈时间自动置顶的 **「全策略节点健康体检与 EWMA 五项反馈窗口」**，最后把 `8085` 恢复为 **正常**，说明其会在冷却间隔后限量探测并自动恢复。

---

## 六、 评委高频追问与参考回答

- **Q1：为什么要用长度-值（LV）二进制协议，而不直接传 JSON？**
  > A：TCP 是面向字节流的传输协议，高并发下必然出现粘包和半包问题。我们在 `net.hpp` 的 `LVProtocal` 中设计了包含总长度、消息类型、ID 长度的定长包头（网络字节序 `htonl`），接收端通过 `canProcessed()` 先探测长度并拦截负值或超过 `kMaxFrameBytes`（64 KiB）的畸形越界帧，再精确截取反序列化，从根本上解决粘包拆包与异常帧问题。
- **Q2：你的客户端是如何实现同步、Future 异步、回调三种调用的？**
  > A：底层 Muduo 通信全部是异步事件驱动的。我们在 `Requestor` 中为每条请求生成全局唯一 `UuId`，建立 `msg_id -> ReqDescribe(promise / callback)` 的哈希映射并记录创建时间戳（定期清理过期超时请求）。响应回到网络线程时通过 `msg_id` 精确唤醒对应 `std::promise` 或触发用户回调，从而对上层统一屏蔽底层异步细节；同时通过 `MuduoClient::connect()` 的 2s 条件变量超时等待避免目标离线时永久挂起。
- **Q3：你的自适应选路算法和普通轮询相比，在什么场景下优势最明显？会带来探测风暴吗？**
  > A：当分布式集群出现局部网络抖动、GC 停顿或慢节点/故障节点时，传统轮询会无差别继续向异常提供端派发流量。我们的 `Adaptive` 算法基于客户端本地五项反馈指标（`α=0.3` EWMA 延迟、滑动窗口失败率、连续失败次数、在途并发、反馈新鲜度）动态绕过劣化节点；在恢复阶段采用 **冷却时间指数退避 + `probe_inflight` 单请求限量探测锁 + `5000ms` 探测锁超时自愈机制**，同一时刻最多只放行 1 个探测包，彻底杜绝探测风暴且不会永久锁死。
- **Q4：为什么平均延迟采用 EWMA（指数加权移动平均）而不是简单算术平均？为什么要豁免传参校验错误？**
  > A：简单滑动窗口算术平均值对老旧慢样本下降很慢，而 EWMA（`α=0.3`）让最新响应权重最高、历史尖刺快速指数衰减，节点性能抖动与恢复能更快反映在路由权重中。同时我们在 `RpcClient` 中透传服务端 `RCode`：当错误为 `RCODE_INVALID_PARAMS`（客户端自己传错参数类型）时，服务节点本身是健康响应的，因此仅释放 `inflight` 并发槽位而不累计失败率，防止调用端失误把健康服务节点误熔断隔离。
- **Q5：Pub/Sub 中的 `No Local` 屏蔽回环和“多服务调用端”架构解决什么问题？**
  > A：`TopicManager` 采用共享总线频道模型，同时在 `TopicRequest` 中借鉴 MQTT 5.0 协议补充可选 `no_local` 字段：客户端默认勾选后，作为发布方不会重复收到自己刚发的广播（防止收件计数虚增与事件自触发死循环）。而在 RPC 侧，系统内置了 `gateway-console`、`order-consumer`、`bench-runner` 三个独立的 `RpcClient` 服务调用端实例，各端独立维护服务发现缓存、连接池与 EWMA 状态机，真实模拟多对多分布式调用拓扑与隔离故障视角。
