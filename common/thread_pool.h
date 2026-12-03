#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace impus {

// 固定线程数 + 有界队列背压线程池。
// 用途：承载异步 gRPC 调用、Kafka 消费后并行推送与 MySQL 异步落盘。
// 当队列达到 max_queue_size 时，Submit() 会阻塞施加背压，防止下游变慢导致内存无限制膨胀（OOM）。
class ThreadPool {
 public:
  explicit ThreadPool(size_t thread_num = 0,
                      const std::string& name = "",
                      size_t max_queue_size = 65536);
  ~ThreadPool();

  void Start();
  // 停止接收新任务，并等待所有已入队任务执行完成后再退出工作线程（优雅排空）。
  void Stop();

  // 阻塞式提交任务；返回 false 表示线程池正在停止、任务被拒绝。
  bool Submit(std::function<void()> task);

  size_t size() const { return thread_num_; }
  size_t PendingCount() const;

 private:
  void WorkerLoop(size_t worker_id);

  size_t thread_num_;
  std::string name_;
  size_t max_queue_size_;
  std::vector<std::thread> workers_;
  std::queue<std::function<void()>> tasks_;
  mutable std::mutex mutex_;
  std::condition_variable not_empty_cv_;
  std::condition_variable not_full_cv_;
  bool stopping_{false};
};

}  // namespace impus
