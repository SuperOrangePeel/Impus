#pragma once

#include <cstddef>
#include <string>

namespace impus {

// 统一服务配置结构（由 comet / logic / job 共用，支持 key=value 文件加载及环境变量覆盖）
struct Config {
  std::string listen_addr;
  int listen_port{0};
  // logic HTTP 端口（未显式配置时自动推导为 listen_port + 1）
  int http_port{0};
  std::string logic_grpc_target;

  // Kafka 配置
  std::string kafka_brokers;
  std::string kafka_push_topic;
  std::string kafka_broadcast_topic;
  std::string kafka_consumer_group;

  // Redis 连接池配置
  std::string redis_host;
  int redis_port{6379};
  std::string redis_password;
  int redis_db{0};
  int redis_pool_size{4};
  int redis_max_pool_size{0};
  int redis_connect_timeout_ms{2000};
  int redis_rw_timeout_ms{2000};
  int redis_idle_timeout_ms{60000};

  // MySQL 连接池配置
  std::string mysql_host;
  int mysql_port{3306};
  std::string mysql_user;
  std::string mysql_password;
  std::string mysql_db;
  int mysql_pool_size{4};
  int mysql_pool_min_size{0};
  int mysql_pool_max_size{0};
  int mysql_idle_timeout_ms{60000};

  // Comet 节点标识与 Job 推送目标表（格式：id=addr,id2=addr2）
  std::string comet_id;
  std::string comet_targets;

  // Comet 并发与端口配置
  int comet_io_threads{4};
  int comet_grpc_pool_size{4};
  // comet 对 Job 暴露的 gRPC 端口（未显式配置时自动推导为 listen_port + 100）
  int comet_grpc_port{0};

  // gRPC 流模式开关：Comet -> Logic 双向流 / Job -> Comet 客户端流
  bool use_grpc_stream{false};
  int grpc_stream_count{1};
  bool use_push_stream{false};

  // 线程池与有界队列背压参数
  int job_rpc_worker_threads{8};
  int http_threads{4};
  size_t max_queue_size{65536};

  // Logic 路由本地缓存与滑动窗口限流配置
  int route_cache_ttl_ms{1000};
  size_t route_cache_max_entries{100000};
  bool rate_limit_enabled{true};
  int rate_limit_window_ms{1000};
  int rate_limit_max_count{50};

  // 管理后台预设账号（密码建议通过环境变量 IMPUS_ADMIN_PASSWORD 注入）
  std::string admin_account;
  std::string admin_password;
};

// 从 key=value 配置文件加载参数，并自动应用 IMPUS_* 环境变量覆盖。
Config LoadConfig(const std::string& path);

}  // namespace impus
