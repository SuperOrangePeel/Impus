#include "thread_pool.h"

#include "logging.h"

namespace impus {

ThreadPool::ThreadPool(size_t thread_num,
                       const std::string& name,
                       size_t max_queue_size)
    : thread_num_(thread_num), name_(name), max_queue_size_(max_queue_size) {}

ThreadPool::~ThreadPool() {
  Stop();
}

void ThreadPool::Start() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!workers_.empty()) {
    return;
  }
  stopping_ = false;
  workers_.reserve(thread_num_);
  for (size_t i = 0; i < thread_num_; ++i) {
    workers_.emplace_back([this, i]() { WorkerLoop(i); });
  }
  LogInfo("ThreadPool " + name_ + " started with " + std::to_string(thread_num_) +
          " threads (max_queue=" + std::to_string(max_queue_size_) + ")");
}

void ThreadPool::Stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_ && workers_.empty()) return;
    stopping_ = true;
  }
  // 同时唤醒等待任务的 worker 和因队列满而阻塞的生产者
  not_empty_cv_.notify_all();
  not_full_cv_.notify_all();
  for (auto& t : workers_) {
    if (t.joinable()) {
      t.join();
    }
  }
  workers_.clear();
}

bool ThreadPool::Submit(std::function<void()> task) {
  if (!task) return false;
  {
    std::unique_lock<std::mutex> lock(mutex_);
    if (max_queue_size_ > 0) {
      not_full_cv_.wait(lock, [this]() {
        return stopping_ || tasks_.size() < max_queue_size_;
      });
    }
    if (stopping_) return false;
    tasks_.push(std::move(task));
  }
  not_empty_cv_.notify_one();
  return true;
}

size_t ThreadPool::PendingCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return tasks_.size();
}

void ThreadPool::WorkerLoop(size_t worker_id) {
  while (true) {
    std::function<void()> task;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      not_empty_cv_.wait(lock, [this]() { return stopping_ || !tasks_.empty(); });
      if (stopping_ && tasks_.empty()) {
        return;
      }
      task = std::move(tasks_.front());
      tasks_.pop();
    }
    not_full_cv_.notify_one();

    try {
      task();
    } catch (const std::exception& ex) {
      LogError("ThreadPool " + name_ + " worker " + std::to_string(worker_id) +
               " caught exception: " + ex.what());
    } catch (...) {
      LogError("ThreadPool " + name_ + " worker " + std::to_string(worker_id) +
               " caught unknown exception");
    }
  }
}

}  // namespace impus
