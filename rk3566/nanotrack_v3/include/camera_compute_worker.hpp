#pragma once

#include <condition_variable>
#include <cerrno>
#include <exception>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <sched.h>

namespace nanotrack {

// Only the camera computation runs here. The caller waits for completion, so
// there is no queued/stale frame, no borrowed buffer after return and no change
// to the host callback thread's affinity. RK3588 cores 4..7 are the big cores.
class SynchronousCameraWorker {
 public:
  ~SynchronousCameraWorker() {
    { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; }
    ready_.notify_one();
    if (thread_.joinable()) thread_.join();
  }
  void run(std::function<void()> job) { submit(std::move(job)); wait(); }
  void submit(std::function<void()> job) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!done_) throw std::logic_error("camera job already pending");
    if (!thread_.joinable()) thread_ = std::thread([this] { loop(); });
    error_ = nullptr;
    job_ = std::move(job);
    done_ = false;
    ready_.notify_one();
  }
  void wait() {
    std::unique_lock<std::mutex> lock(mutex_);
    finished_.wait(lock,[this] { return done_; });
    if (error_) std::rethrow_exception(error_);
  }
  int cpu() const { return cpu_; }
  int affinity_error() const { return affinity_error_; }

 private:
  void loop() {
#if defined(__aarch64__)
    cpu_set_t big; CPU_ZERO(&big);
    for (int cpu = 4; cpu < 8; ++cpu) CPU_SET(cpu,&big);
    if (sched_setaffinity(0,sizeof(big),&big) != 0) affinity_error_ = errno;
#endif
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      ready_.wait(lock,[this] { return stopping_ || static_cast<bool>(job_); });
      if (stopping_) return;
      auto job = std::move(job_);job_ = {};
      lock.unlock();
      std::exception_ptr error;
      try { job(); } catch (...) { error = std::current_exception(); }
      const int cpu = sched_getcpu();
      // Destroy the closure while the caller is still waiting.
      job = {};
      lock.lock();cpu_ = cpu;error_ = error;done_ = true;
      finished_.notify_one();
    }
  }
  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable ready_,finished_;
  std::function<void()> job_;
  std::exception_ptr error_;
  bool stopping_ = false,done_ = true;
  int cpu_ = -1,affinity_error_ = 0;
};
}  // namespace nanotrack
