#include "config.h"

#include "logging.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace impus {

namespace {

void Trim(std::string& s) {
  size_t start = s.find_first_not_of(" \t\r\n");
  size_t end = s.find_last_not_of(" \t\r\n");
  if (start == std::string::npos || end == std::string::npos) {
    s.clear();
  } else {
    s = s.substr(start, end - start + 1);
  }
}

bool ParseBool(const std::string& v) {
  return v == "true" || v == "1" || v == "yes" || v == "on";
}

void ApplyEnvOverrides(Config* cfg) {
  auto get_env = [](const char* name) -> std::string {
    const char* val = std::getenv(name);
    return val ? std::string(val) : std::string();
  };

  if (auto v = get_env("IMPUS_KAFKA_BROKERS"); !v.empty()) cfg->kafka_brokers = v;
  if (auto v = get_env("IMPUS_REDIS_HOST"); !v.empty()) cfg->redis_host = v;
  if (auto v = get_env("IMPUS_REDIS_PORT"); !v.empty()) cfg->redis_port = std::stoi(v);
  if (auto v = get_env("IMPUS_REDIS_PASSWORD"); !v.empty()) cfg->redis_password = v;
  if (auto v = get_env("IMPUS_MYSQL_HOST"); !v.empty()) cfg->mysql_host = v;
  if (auto v = get_env("IMPUS_MYSQL_PORT"); !v.empty()) cfg->mysql_port = std::stoi(v);
  if (auto v = get_env("IMPUS_MYSQL_USER"); !v.empty()) cfg->mysql_user = v;
  if (auto v = get_env("IMPUS_MYSQL_PASSWORD"); !v.empty()) cfg->mysql_password = v;
  if (auto v = get_env("IMPUS_MYSQL_DB"); !v.empty()) cfg->mysql_db = v;
  if (auto v = get_env("IMPUS_ADMIN_ACCOUNT"); !v.empty()) cfg->admin_account = v;
  if (auto v = get_env("IMPUS_ADMIN_PASSWORD"); !v.empty()) cfg->admin_password = v;
  if (auto v = get_env("IMPUS_RATE_LIMIT_ENABLED"); !v.empty()) {
    cfg->rate_limit_enabled = ParseBool(v);
  }
}

}  // namespace

Config LoadConfig(const std::string& path) {
  Config cfg;
  cfg.listen_addr = "0.0.0.0";
  cfg.listen_port = 9000;
  cfg.logic_grpc_target = "127.0.0.1:9100";
  cfg.kafka_brokers = "127.0.0.1:9092";
  cfg.kafka_push_topic = "push_to_comet";
  cfg.kafka_broadcast_topic = "broadcast_task";
  cfg.kafka_consumer_group = "impus_group";
  cfg.redis_host = "127.0.0.1";
  cfg.redis_port = 6379;
  cfg.redis_db = 0;
  cfg.redis_pool_size = 4;
  cfg.mysql_host = "127.0.0.1";
  cfg.mysql_port = 3306;
  cfg.mysql_user = "root";
  cfg.mysql_db = "impus";
  cfg.mysql_pool_size = 4;
  cfg.comet_id = "comet-1";
  cfg.comet_io_threads = 4;
  cfg.comet_grpc_pool_size = 4;
  cfg.job_rpc_worker_threads = 8;
  cfg.admin_account = "admin";

  // 显式记录端口是否由配置文件指定，修复原先默认非零值导致自动推导分支失效的缺陷
  bool http_port_set = false;
  bool comet_grpc_port_set = false;

  std::ifstream fin(path);
  if (!fin) {
    LogWarn("LoadConfig open file failed: " + path + ", fallback to defaults + env");
  } else {
    std::string line;
    while (std::getline(fin, line)) {
      Trim(line);
      if (line.empty() || line[0] == '#') continue;
      auto pos = line.find('=');
      if (pos == std::string::npos) continue;
      std::string key = line.substr(0, pos);
      std::string value = line.substr(pos + 1);
      Trim(key);
      Trim(value);

      if (key == "listen_addr") cfg.listen_addr = value;
      else if (key == "listen_port") cfg.listen_port = std::stoi(value);
      else if (key == "http_port") {
        cfg.http_port = std::stoi(value);
        http_port_set = true;
      } else if (key == "logic_grpc_target") cfg.logic_grpc_target = value;
      else if (key == "kafka_brokers") cfg.kafka_brokers = value;
      else if (key == "kafka_push_topic") cfg.kafka_push_topic = value;
      else if (key == "kafka_broadcast_topic") cfg.kafka_broadcast_topic = value;
      else if (key == "kafka_consumer_group") cfg.kafka_consumer_group = value;
      else if (key == "redis_host") cfg.redis_host = value;
      else if (key == "redis_port") cfg.redis_port = std::stoi(value);
      else if (key == "redis_password") cfg.redis_password = value;
      else if (key == "redis_db") cfg.redis_db = std::stoi(value);
      else if (key == "redis_pool_size") cfg.redis_pool_size = std::stoi(value);
      else if (key == "redis_max_pool_size") cfg.redis_max_pool_size = std::stoi(value);
      else if (key == "redis_connect_timeout_ms") cfg.redis_connect_timeout_ms = std::stoi(value);
      else if (key == "redis_rw_timeout_ms") cfg.redis_rw_timeout_ms = std::stoi(value);
      else if (key == "redis_idle_timeout_ms") cfg.redis_idle_timeout_ms = std::stoi(value);
      else if (key == "mysql_host") cfg.mysql_host = value;
      else if (key == "mysql_port") cfg.mysql_port = std::stoi(value);
      else if (key == "mysql_user") cfg.mysql_user = value;
      else if (key == "mysql_password") cfg.mysql_password = value;
      else if (key == "mysql_db") cfg.mysql_db = value;
      else if (key == "mysql_pool_size") cfg.mysql_pool_size = std::stoi(value);
      else if (key == "mysql_pool_min_size") cfg.mysql_pool_min_size = std::stoi(value);
      else if (key == "mysql_pool_max_size") cfg.mysql_pool_max_size = std::stoi(value);
      else if (key == "mysql_idle_timeout_ms") cfg.mysql_idle_timeout_ms = std::stoi(value);
      else if (key == "comet_id") cfg.comet_id = value;
      else if (key == "comet_targets") cfg.comet_targets = value;
      else if (key == "comet_io_threads") cfg.comet_io_threads = std::stoi(value);
      else if (key == "comet_grpc_pool_size") cfg.comet_grpc_pool_size = std::stoi(value);
      else if (key == "comet_grpc_port") {
        cfg.comet_grpc_port = std::stoi(value);
        comet_grpc_port_set = true;
      } else if (key == "use_grpc_stream") cfg.use_grpc_stream = ParseBool(value);
      else if (key == "grpc_stream_count") cfg.grpc_stream_count = std::stoi(value);
      else if (key == "use_push_stream") cfg.use_push_stream = ParseBool(value);
      else if (key == "job_rpc_worker_threads") cfg.job_rpc_worker_threads = std::stoi(value);
      else if (key == "http_threads") cfg.http_threads = std::stoi(value);
      else if (key == "max_queue_size") cfg.max_queue_size = static_cast<size_t>(std::stoull(value));
      else if (key == "route_cache_ttl_ms") cfg.route_cache_ttl_ms = std::stoi(value);
      else if (key == "route_cache_max_entries") cfg.route_cache_max_entries = static_cast<size_t>(std::stoull(value));
      else if (key == "rate_limit_enabled") cfg.rate_limit_enabled = ParseBool(value);
      else if (key == "rate_limit_window_ms") cfg.rate_limit_window_ms = std::stoi(value);
      else if (key == "rate_limit_max_count") cfg.rate_limit_max_count = std::stoi(value);
      else if (key == "admin_account") cfg.admin_account = value;
      else if (key == "admin_password") cfg.admin_password = value;
    }
  }

  if (!http_port_set) {
    cfg.http_port = cfg.listen_port + 1;
  }
  if (!comet_grpc_port_set) {
    cfg.comet_grpc_port = cfg.listen_port + 100;
  }

  ApplyEnvOverrides(&cfg);
  return cfg;
}

}  // namespace impus
