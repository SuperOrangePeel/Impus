# Impus

一个基于 C++17 编写的分布式实时消息推送系统，参考 goim 拆分为 **Comet（接入层）+ Logic（逻辑层）+ Job（异步消费层）** 三层架构。

支持**单聊、聊天室、视频实时弹幕、全员广播**四种消息场景，内置多端在线路由、消息有序编号、离线消息持久化、防刷屏限流、网页演示端以及压测工具。

---

## 目录

- [一、功能介绍](#一功能介绍)
- [二、系统架构图](#二系统架构图)
- [三、性能数据](#三性能数据)
- [四、快速启动](#四快速启动)
- [五、目录结构](#五目录结构)
- [六、常用配置与环境变量](#六常用配置与环境变量)

---

## 一、功能介绍

### 1. 单聊消息（支持多端同步、严格有序、离线不丢）

两个人私聊时，每条消息都会分配会话内严格递增的序号，并且会返回带回执编号的确认包，方便前端确认“哪条发成功了”。

- **多端同时在线**：比如用户 A 同时在电脑网页和手机上登录，B 给 A 发一条 `“今晚 8 点开会”`，A 的电脑和手机会同时收到推送；关掉电脑网页后，手机端依然正常在线，不会互相顶掉。
- **离线自动留存**：如果发送时对方不在线，系统会跳过实时推送，但依然把消息异步存进 MySQL；等对方重新登录后拉取历史记录，不会漏掉离线期间的消息，也能根据已读游标统计未读数。

### 2. 聊天室（按房间精准推送，异常断线自动退房）

适合直播间聊天、游戏大厅、多人讨论房间等高并发群发场景。

- **只推给有人的节点**：比如有 3 台接入节点，1001 号房间里的人都在节点 1 和节点 2 上，节点 3 上没人进这个房间，发消息时就只会投递给节点 1 和节点 2，不会全集群盲广播。
- **关页面自动扣人数**：用户进了聊天室后如果直接把浏览器叉掉（或者断网），接入节点检测到连接断开后会自动把该用户移出房间并扣减在线人数，避免出现“人早就走了但房间人数一直虚高”的情况。

### 3. 视频弹幕（实时飘屏 + 拖动进度条回放）

支持直播实时弹幕和点播视频时间轴弹幕两种用法：

- **举个例子**：观众 A 看视频看到 `01:25`（85000 ms）时发了一条 `“前方高能”`，正在看同一视频的在线观众会立刻实时收到这条弹幕；之后新打开视频的观众播放或拖动进度条到 `01:25` 时，接口按时间区间从数据库拉取历史弹幕，同样能看到这条弹幕。

### 4. 系统全局广播

管理员可以通过后台接口发送全员公告（例如 `“今晚 23:00 系统维护 10 分钟”`），任务经队列异步分发到所有接入节点，当前在线的全部连接都会实时收到广播推送。

### 5. 单用户防刷屏限流

为防止个别账号或脚本疯狂刷屏把聊天室和数据库打爆，逻辑层内置了按用户维度的滑动窗口限流（默认开启，可配置开关和阈值）：

- **举个例子**：配置每人每 `1000 ms` 最多发 `50` 条消息。如果某个账号在一瞬间连发 `70` 条，前 `50` 条会正常发出并返回 ACK，后 `20` 条会立刻被拦截返回 `rate limit exceeded`，而且被拒的请求不会额外拉长封禁窗口。

### 6. 账号安全、监控与压测工具

- **密码安全存储**：注册时服务端自动为每个密码生成独立随机盐做 SHA-256 哈希后存库，登录采用常量时间校验，不存明文密码。
- **健康检查与监控**：内置 `/health` 健康探针和 Prometheus `/metrics` 指标接口，可直接查看上行消息总量、被限流拦截数、广播任务数。
- **开箱即用的网页演示和压测工具**：自带单聊/聊天室/弹幕/管理后台演示页，以及基于 `epoll` 的 WebSocket 和 HTTP 压测程序，方便本地直接验证吞吐。

---

## 二、系统架构图

### 1. 三层架构总览

```mermaid
flowchart LR
    Client["Web 演示端 / 业务客户端"] -->|"WebSocket (:9200)<br/>长连接 · 心跳保活"| Comet["Comet 接入层<br/>长连接管理 · RFC 6455 帧解析 · 本机房间表"]
    Client -->|"HTTP (:9101)<br/>注册登录 · 历史消息 · 弹幕"| Logic

    Comet -->|"gRPC 双向流 (:9100)<br/>断线自动重连"| Logic["Logic 逻辑层<br/>鉴权 · 路由缓存 · 滑动窗口限流 · 序号分配"]
    Logic --> Redis[("Redis (:6379)<br/>Token · 多端路由 · 序号 · 限流")]
    Logic -->|"按 comet_id 分区投递"| Kafka[("Kafka (:9092)<br/>push_to_comet / broadcast_task")]

    Kafka -->|"推送消费组"| JobPush["Job 消费层 · PushHandler<br/>指数退避重试 + 死信日志"]
    Kafka -->|"持久化消费组 (独立隔离)"| JobPersist["Job 消费层 · PersistHandler<br/>参数化预编译幂等落盘"]

    JobPush -->|"gRPC 下行推送 (:9205)"| Comet
    JobPersist --> MySQL[("MySQL (:3306)<br/>用户 · 会话 · 消息 · 弹幕")]
    Logic --> MySQL
    Logic -.->|"/metrics :9101"| Prom["Prometheus / Grafana"]
```

### 2. 一条单聊消息的完整链路

```mermaid
sequenceDiagram
    autonumber
    participant A as 发送方 Client A
    participant C as Comet 接入层
    participant L as Logic 逻辑层
    participant R as Redis
    participant K as Kafka
    participant J as Job (双消费组)
    participant M as MySQL
    participant B as 接收方 Client B

    A->>C: WebSocket 发送单聊 JSON (带 client_msg_id)
    C->>L: gRPC 双向流转发上行消息
    L->>R: 原子 Lua 滑动窗口限流校验 + INCR 分配 msg_seq
    L->>R: 查接收方路由 (本地缓存优先，未命中查 Redis)
    L->>K: 投递到 push_to_comet Topic
    L-->>C: 返回含 msg_id / msg_seq / client_msg_id 的回执
    C-->>A: WebSocket 推送 ACK 确认帧

    par 推送消费组（低延迟在线送达）
        K->>J: PushHandler 拉取消息
        J->>C: gRPC PushToComet 推送至目标节点
        C-->>B: WebSocket 实时下发消息
    and 持久化消费组（异步解耦落盘）
        K->>J: PersistHandler 拉取消息
        J->>M: MYSQL_STMT 参数化幂等写入 message 表
    end
```

---

## 三、性能数据

> **测试环境**：Ubuntu 24.04 ARM64 虚拟机（6 核 CPU），MySQL、Redis、Kafka、Comet、Logic、Job 及压测程序**全部运行在同一台 6 核机器上**，Release 编译，开启 Comet↔Logic 4 路 gRPC 双向流，关闭单用户限流以测极限吞吐。
>
> **统计口径**：WebSocket 压测工具会**等待全部消息都收到服务端返回的 ACK 确认帧**后再停止计时（真实端到端闭环，而非仅测本地写缓冲区速度）。

| 压测场景 | 并发与总量 | 实测吞吐 | 失败 / 错误数 | 说明 |
| :--- | :--- | :---: | :---: | :--- |
| **WebSocket 单聊（端到端 ACK）** | 100 并发 × 500 条 = `50,000` 条 | **29,376 req/s**（峰值 31,191） | `0` | 1.70 s 完成全部 5 万条 ACK 闭环 |
| **WebSocket 单聊（高并发 ACK）** | 200 并发 × 500 条 = `100,000` 条 | **23,225 req/s** | `0` | 4.31 s 完成全部 10 万条 ACK 闭环 |
| **WebSocket 聊天室扩散** | 50 用户同房 × 200 条 = `10,050` 上行 | 上行 **14,341 req/s**<br/>总收帧 **22,440 frames/s** | `0` | 0.70 s 完成，含房间下行推送帧 |
| **HTTP 发消息接口** | 50 并发 × 400 条 = `20,000` 请求 | **19,990 req/s**（空闲基线）<br/>9,996 req/s（后台重载） | `0` | Keep-Alive (`pipeline=1`)，1.00 s 完成 |
| **Redis Lua 滑动窗口限流** | 阈值 `50 / 1000ms`，瞬时突发 70 条 | 放行 `50` / 拦截 `20` | — | 同毫秒突发拦截准确率 **100%** |

### 本地复现压测命令

```bash
# 关闭单用户限流启动服务，测极限吞吐
IMPUS_MYSQL_PASSWORD=your_pwd IMPUS_RATE_LIMIT_ENABLED=false ./scripts/start_all.sh

# 1. WebSocket 单聊端到端 ACK 压测
./build/load_test/async_ws_bench --connections 100 --workers 4 --messages 500 --to-user 1

# 2. WebSocket 聊天室扩散压测
./build/load_test/async_ws_bench --connections 50 --workers 4 --messages 200 --room-id 1002

# 3. HTTP 消息接口压测（先登录获取 TOKEN）
./build/load_test/http_bench --connections 50 --messages 400 --threads 4 --pipeline 1 --token "$TOKEN"
```

---

## 四、快速启动

### 1. 安装依赖（Ubuntu 22.04 / 24.04）

```bash
sudo apt-get update && sudo apt-get install -y \
    build-essential cmake pkg-config \
    libgrpc++-dev libprotobuf-dev protobuf-compiler-grpc \
    librdkafka-dev libhiredis-dev libmysqlclient-dev \
    nlohmann-json3-dev libssl-dev zlib1g-dev libc-ares-dev
```

### 2. 编译与运行单元测试

```bash
git clone https://github.com/SuperOrangePeel/Impus.git
cd Impus

cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)

# 运行 C++ 单元测试（密码加盐哈希、有界线程池、WebSocket 帧编码、配置覆盖）
ctest --test-dir build --output-on-failure
```

### 3. 准备基础组件（MySQL / Redis / Kafka）

```bash
# 1) 初始化 impus 数据库（支持幂等重复执行）
mysql -h 127.0.0.1 -u root -p < sql/schema.sql

# 2) 确保 Redis 已启动（默认 127.0.0.1:6379）
redis-cli ping

# 3) 启动 Kafka（以 KRaft 模式为例）并创建两个 Topic
$KAFKA_HOME/bin/kafka-server-start.sh -daemon $KAFKA_HOME/config/kraft/server.properties
$KAFKA_HOME/bin/kafka-topics.sh --create --if-not-exists --topic push_to_comet --partitions 4 --replication-factor 1 --bootstrap-server 127.0.0.1:9092
$KAFKA_HOME/bin/kafka-topics.sh --create --if-not-exists --topic broadcast_task --partitions 1 --replication-factor 1 --bootstrap-server 127.0.0.1:9092
```

### 4. 一键启动全部服务

密码建议通过环境变量注入，无需修改配置文件提交到代码库：

```bash
export IMPUS_MYSQL_PASSWORD="your_mysql_password"
export IMPUS_ADMIN_PASSWORD="your_admin_password"   # 可选：启用管理后台登录
export IMPUS_START_WEB=1                            # 可选：同时启动 Web 演示服务 (:9001)

./scripts/start_all.sh
./scripts/status.sh
```

### 5. 验证接口

```bash
# 检查健康状态与 Prometheus 指标
curl -s http://127.0.0.1:9101/health
curl -s http://127.0.0.1:9101/metrics

# 注册一个测试账号（返回 user_id 与 token）
curl -s -X POST http://127.0.0.1:9101/api/register \
  -H "Content-Type: application/json" \
  -d '{"account":"alice","password":"demo_password","name":"Alice"}'

# 如果设置了 IMPUS_START_WEB=1，打开浏览器体验单聊 / 聊天室 / 弹幕页面：
#   http://127.0.0.1:9001/index.html
```

停止全部服务：

```bash
./scripts/stop_all.sh
```

---

## 五、目录结构

```text
Impus/
├── CMakeLists.txt             # 顶层 CMake 构建入口
├── proto/
│   └── impus.proto            # LogicService / CometService Protobuf 协议定义
├── common/                    # 公共基础库：配置(环境变量覆盖)、加盐密码哈希、有界线程池、MySQL/Redis池、Kafka封装、日志
├── comet/                     # 接入层：Muduo WebSocket 服务器、原子态心跳、房间双向索引、gRPC 双向流自动重连
├── logic/                     # 逻辑层：HTTP API、gRPC 编排、Redis Lua 限流、有上限本地路由缓存、MySQL DAO、/metrics
├── job/                       # 消费层：Kafka 推送消费组（指数退避+死信日志）与持久化消费组（MYSQL_STMT 参数化落盘）
├── web_demo/                  # 静态网页演示服务（单聊、聊天室、视频弹幕、管理后台）
├── load_test/                 # 基于 epoll 的 WebSocket / HTTP 压测程序与交互式 CLI
├── tests/                     # C++ 单元测试套件（ctest）
├── conf/                      # 脱敏配置模板（comet.conf / logic.conf / job.conf）
├── sql/schema.sql             # MySQL 数据库幂等建表脚本
├── scripts/                   # 一键启停与状态检查脚本（start_all.sh / stop_all.sh / status.sh）
└── third_party/muduo/         # 精简内嵌定制版 Muduo 网络库源码
```

---

## 六、常用配置与环境变量

`conf/*.conf` 中所有凭据均为占位符，部署时可直接通过环境变量覆盖：

| 环境变量 | 适用服务 | 说明 |
| :--- | :---: | :--- |
| `IMPUS_MYSQL_HOST` / `PORT` / `USER` / `PASSWORD` / `DB` | `logic` / `job` | MySQL 连接信息覆盖 |
| `IMPUS_REDIS_HOST` / `PORT` / `PASSWORD` | `logic` | Redis 连接信息覆盖 |
| `IMPUS_KAFKA_BROKERS` | `logic` / `job` | Kafka Broker 地址列表 |
| `IMPUS_RATE_LIMIT_ENABLED` | `logic` | 是否启用单用户滑动窗口限流（`true` / `false`） |
| `IMPUS_ADMIN_ACCOUNT` / `IMPUS_ADMIN_PASSWORD` | `logic` | 管理后台账号密码（留空默认关闭预设管理员登录） |
| `IMPUS_START_WEB` | `start_all.sh` | 设为 `1` 时同步拉起 `:9001` 演示前端 |
