#include "config.h"
#include "password_hash.h"
#include "thread_pool.h"
#include "websocket_utils.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

using namespace impus;

void TestPasswordHashing() {
  std::string h1 = HashPassword("s3cr3t_pass!");
  std::string h2 = HashPassword("s3cr3t_pass!");
  // 同一明文两次哈希必须产生不同随机盐
  assert(h1 != h2);
  assert(h1.rfind("sha256$", 0) == 0);
  assert(VerifyPassword("s3cr3t_pass!", h1));
  assert(VerifyPassword("s3cr3t_pass!", h2));
  assert(!VerifyPassword("wrong_pass", h1));
  // 兼容旧格式常量时间校验
  assert(VerifyPassword("legacy_token", "legacy_token"));
  assert(!VerifyPassword("legacy_wrong", "legacy_token"));
  std::cout << "[PASS] TestPasswordHashing\n";
}

void TestConfigPortDerivationAndEnvOverride() {
  const std::string tmp = "/tmp/impus_test_cfg.conf";
  {
    std::ofstream ofs(tmp);
    ofs << "listen_port=9500\n"
        << "mysql_password=file_pwd\n"
        << "rate_limit_enabled=true\n"
        << "rate_limit_max_count=88\n";
  }
  setenv("IMPUS_MYSQL_PASSWORD", "env_override_pwd", 1);
  Config cfg = LoadConfig(tmp);
  unsetenv("IMPUS_MYSQL_PASSWORD");
  std::remove(tmp.c_str());

  // 修复后的端口推导逻辑：未显式指定时基于新的 listen_port 推导
  assert(cfg.listen_port == 9500);
  assert(cfg.http_port == 9501);
  assert(cfg.comet_grpc_port == 9600);
  assert(cfg.mysql_password == "env_override_pwd");
  assert(cfg.rate_limit_enabled == true);
  assert(cfg.rate_limit_max_count == 88);
  std::cout << "[PASS] TestConfigPortDerivationAndEnvOverride\n";
}

void TestBoundedThreadPoolBackpressureAndDrain() {
  ThreadPool pool(2, "test_pool", 4);
  pool.Start();

  std::atomic<int> done{0};
  const int kTasks = 40;
  for (int i = 0; i < kTasks; ++i) {
    bool ok = pool.Submit([&done]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      done.fetch_add(1, std::memory_order_relaxed);
    });
    assert(ok);
  }
  pool.Stop();
  // Stop() 必须排空所有已入队任务
  assert(done.load() == kTasks);
  assert(!pool.Submit([]() {}));
  std::cout << "[PASS] TestBoundedThreadPoolBackpressureAndDrain\n";
}

void TestWebSocketFramingAndParsing() {
  // 1) 短帧 (<126 bytes)
  std::string small_frame = BuildWebSocketTextFrame("hello");
  assert(static_cast<unsigned char>(small_frame[0]) == 0x81);
  assert(static_cast<unsigned char>(small_frame[1]) == 5);
  assert(small_frame.substr(2) == "hello");

  // 2) 中等帧 (126 ~ 65535 bytes)
  std::string med_payload(300, 'a');
  std::string med_frame = BuildWebSocketTextFrame(med_payload);
  assert(static_cast<unsigned char>(med_frame[1]) == 126);
  uint16_t decoded_len = (static_cast<unsigned char>(med_frame[2]) << 8) |
                         static_cast<unsigned char>(med_frame[3]);
  assert(decoded_len == 300);
  assert(med_frame.size() == 4 + 300);

  // 3) 业务 JSON 解析
  UpstreamMessageMeta meta;
  assert(ParseUpstreamMessage(
      R"({"type":"single_chat","to_user_id":42,"client_msg_id":"c-1","text":"hi"})",
      &meta));
  assert(meta.type == "single_chat");
  assert(meta.to_user_id == 42);
  assert(meta.client_msg_id == "c-1");

  // 4) 拒绝非法 JSON 或空路由消息
  assert(!ParseUpstreamMessage("not-json", &meta));
  assert(!ParseUpstreamMessage("{}", &meta));
  std::cout << "[PASS] TestWebSocketFramingAndParsing\n";
}

int main() {
  TestPasswordHashing();
  TestConfigPortDerivationAndEnvOverride();
  TestBoundedThreadPoolBackpressureAndDrain();
  TestWebSocketFramingAndParsing();
  std::cout << "All Impus unit tests passed.\n";
  return 0;
}
