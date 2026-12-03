#include "persist_handler.h"

#include "logging.h"

#include <chrono>
#include <cstring>
#include <thread>

namespace impus {

PersistHandler::PersistHandler(const Config& cfg)
    : cfg_(cfg),
      persist_pool_(cfg.mysql_pool_size > 0 ? cfg.mysql_pool_size : 4,
                    "persist_pool",
                    cfg.max_queue_size) {}

bool PersistHandler::Init() {
  if (cfg_.mysql_host.empty()) {
    LogError("[PersistHandler] MySQL host not configured");
    return false;
  }

  MySqlConfig mysql_cfg;
  mysql_cfg.host = cfg_.mysql_host;
  mysql_cfg.port = cfg_.mysql_port;
  mysql_cfg.user = cfg_.mysql_user;
  mysql_cfg.password = cfg_.mysql_password;
  mysql_cfg.db = cfg_.mysql_db;
  mysql_cfg.pool_size = cfg_.mysql_pool_size > 0 ? cfg_.mysql_pool_size : 8;

  mysql_pool_ = std::make_unique<MySqlConnectionPool>();
  if (!mysql_pool_->Init(mysql_cfg)) {
    LogError("[PersistHandler] MySQL pool init failed");
    return false;
  }
  LogInfo("[PersistHandler] MySQL pool initialized");

  if (cfg_.kafka_brokers.empty()) {
    LogError("[PersistHandler] Kafka brokers not configured");
    return false;
  }

  // 与推送服务隔离消费组（impus_group_persist），MySQL 抖动不会拖慢实时在线推送
  KafkaConsumer::Options opts;
  opts.enable_auto_commit = false;
  std::string persist_group = cfg_.kafka_consumer_group + "_persist";

  if (!persist_consumer_.Init(
          cfg_.kafka_brokers,
          persist_group,
          cfg_.kafka_push_topic,
          std::bind(&PersistHandler::HandleMessage,
                    this,
                    std::placeholders::_1,
                    std::placeholders::_2),
          opts)) {
    LogError("[PersistHandler] Kafka persist consumer init failed");
    return false;
  }
  LogInfo("[PersistHandler] Persist consumer initialized, group=" + persist_group);

  persist_pool_.Start();
  return true;
}

void PersistHandler::Start() {
  persist_consumer_.Start();
  LogInfo("[PersistHandler] Started");
}

void PersistHandler::Stop() {
  // 严格按序停机：先停 Kafka 拉取，再排空线程池在途落盘任务，最后关闭 MySQL 连接池
  persist_consumer_.Stop();
  persist_pool_.Stop();
  if (mysql_pool_) {
    mysql_pool_->Stop();
  }
  LogInfo("[PersistHandler] Stopped");
}

void PersistHandler::HandleMessage(const std::string& key, const std::string& value) {
  (void)key;
  // 有界线程池满时阻塞施加背压，避免 MySQL 变慢期间消费过快引发 OOM
  persist_pool_.Submit([this, payload = value]() {
    PushToCometRequest req;
    if (!req.ParseFromString(payload)) {
      LogError("[PersistHandler] Failed to parse PushToCometRequest");
      return;
    }
    if (req.need_persist()) {
      PersistMessage(req);
    }
  });
}

// 使用 MYSQL_STMT 参数化预编译语句执行幂等落盘：
//   - 彻底消除原先 snprintf 拼接 SQL 带来的 SQL 注入与 2000 字节硬截断风险
//   - 依赖 (session_id, msg_seq) 唯一索引 + ON DUPLICATE KEY UPDATE 实现 Kafka 重放幂等
//   - 指数退避重试（100ms -> 400ms -> 1600ms），耗尽后记录 [DLQ] 死信日志
void PersistHandler::PersistMessage(const PushToCometRequest& req) {
  static constexpr int kMaxRetries = 3;
  static constexpr int kBaseBackoffMs = 100;
  static constexpr const char* kInsertSql =
      "INSERT INTO message "
      "(session_id, msg_seq, sender_id, msg_type, content_json, timestamp_ms, client_msg_id) "
      "VALUES (?, ?, ?, ?, ?, ?, ?) "
      "ON DUPLICATE KEY UPDATE session_id=session_id";

  if (!mysql_pool_) return;

  const auto& msg = req.message();
  const std::string& session_id = msg.session_id();
  const std::string& msg_type = msg.msg_type();
  const std::string& content_json = msg.content_json();
  const std::string& client_msg_id = msg.client_msg_id();
  long long msg_seq = static_cast<long long>(msg.msg_seq());
  long long sender_id = static_cast<long long>(msg.sender_id());
  long long timestamp_ms = static_cast<long long>(msg.timestamp_ms());

  for (int attempt = 0; attempt <= kMaxRetries; ++attempt) {
    auto conn_guard = mysql_pool_->Acquire(1000);
    MYSQL* conn = conn_guard.get();
    if (!conn) {
      if (attempt < kMaxRetries) {
        int backoff_ms = kBaseBackoffMs * (1 << (attempt * 2));
        LogError("[PersistHandler] No MySQL connection, retry " +
                 std::to_string(attempt + 1) + "/" + std::to_string(kMaxRetries) +
                 " after " + std::to_string(backoff_ms) + "ms");
        std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
        continue;
      }
      LogError("[DLQ][Persist] All retries exhausted (no connection), msg_id=" +
               msg.msg_id() + " session_id=" + session_id);
      return;
    }

    MYSQL_STMT* stmt = mysql_stmt_init(conn);
    std::string err;
    bool ok = false;
    if (!stmt) {
      err = "mysql_stmt_init failed";
    } else if (mysql_stmt_prepare(stmt, kInsertSql, static_cast<unsigned long>(std::strlen(kInsertSql))) != 0) {
      err = mysql_stmt_error(stmt);
    } else {
      MYSQL_BIND bind[7];
      std::memset(bind, 0, sizeof(bind));

      unsigned long session_len = static_cast<unsigned long>(session_id.size());
      unsigned long type_len = static_cast<unsigned long>(msg_type.size());
      unsigned long content_len = static_cast<unsigned long>(content_json.size());
      unsigned long client_id_len = static_cast<unsigned long>(client_msg_id.size());

      bind[0].buffer_type = MYSQL_TYPE_STRING;
      bind[0].buffer = const_cast<char*>(session_id.data());
      bind[0].buffer_length = session_len;
      bind[0].length = &session_len;

      bind[1].buffer_type = MYSQL_TYPE_LONGLONG;
      bind[1].buffer = &msg_seq;

      bind[2].buffer_type = MYSQL_TYPE_LONGLONG;
      bind[2].buffer = &sender_id;

      bind[3].buffer_type = MYSQL_TYPE_STRING;
      bind[3].buffer = const_cast<char*>(msg_type.data());
      bind[3].buffer_length = type_len;
      bind[3].length = &type_len;

      bind[4].buffer_type = MYSQL_TYPE_STRING;
      bind[4].buffer = const_cast<char*>(content_json.data());
      bind[4].buffer_length = content_len;
      bind[4].length = &content_len;

      bind[5].buffer_type = MYSQL_TYPE_LONGLONG;
      bind[5].buffer = &timestamp_ms;

      bind[6].buffer_type = MYSQL_TYPE_STRING;
      bind[6].buffer = const_cast<char*>(client_msg_id.data());
      bind[6].buffer_length = client_id_len;
      bind[6].length = &client_id_len;

      if (mysql_stmt_bind_param(stmt, bind) != 0) {
        err = mysql_stmt_error(stmt);
      } else if (mysql_stmt_execute(stmt) != 0) {
        err = mysql_stmt_error(stmt);
      } else {
        ok = true;
      }
    }

    if (stmt) {
      mysql_stmt_close(stmt);
    }
    if (ok) {
      return;
    }

    if (attempt < kMaxRetries) {
      int backoff_ms = kBaseBackoffMs * (1 << (attempt * 2));
      LogError("[PersistHandler] MySQL persist retry " +
               std::to_string(attempt + 1) + "/" + std::to_string(kMaxRetries) +
               " after " + std::to_string(backoff_ms) + "ms, error: " + err);
      std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
    } else {
      LogError("[DLQ][Persist] All retries exhausted, msg_id=" + msg.msg_id() +
               " session_id=" + session_id + " error: " + err);
    }
  }
}

}  // namespace impus
