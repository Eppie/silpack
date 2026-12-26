#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace silpack {

// A few threads that share the work of a loop. To give the same result on every computer, the
// parts of a loop must not depend on each other, nor on the number of threads.
class WorkerPool {
 public:
  /// The calling thread counts as one of them.
  explicit WorkerPool(std::size_t threads) {
    for (std::size_t i = 1; i < threads; ++i) threads_.emplace_back([this] { serve(); });
  }
  ~WorkerPool() {
    {
      const std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_all();
    for (std::thread& thread : threads_) thread.join();
  }
  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  /// Calls work(0) to work(count - 1), and returns when all are done.
  void run(std::size_t count, const std::function<void(std::size_t)>& work) {
    std::unique_lock lock(mutex_);
    work_ = &work;
    count_ = count;
    next_ = 0;
    left_ = count;
    wake_.notify_all();
    takeParts(lock);
    done_.wait(lock, [this] { return left_ == 0; });
  }

 private:
  void serve() {
    std::unique_lock lock(mutex_);
    while (true) {
      wake_.wait(lock, [this] { return stopping_ || next_ < count_; });
      if (stopping_) return;
      takeParts(lock);
    }
  }

  void takeParts(std::unique_lock<std::mutex>& lock) {
    while (next_ < count_) {
      const std::size_t part = next_++;
      const auto& work = *work_;
      lock.unlock();
      work(part);
      lock.lock();
      if (--left_ == 0) done_.notify_all();
    }
  }

  std::vector<std::thread> threads_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::condition_variable done_;
  const std::function<void(std::size_t)>* work_ = nullptr;
  std::size_t count_ = 0;
  std::size_t next_ = 0;
  std::size_t left_ = 0;
  bool stopping_ = false;
};

}  // namespace silpack
