#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "core/team.h"

namespace silpack {

// Reuse threads for repeated training batches. One caller at a time, with
// the calling thread participating. Store results by index, never by finish order.
class WorkerPool {
 public:
  using Work = std::function<void(std::size_t)>;

  explicit WorkerPool(std::size_t threads) {
    // Do not dispatch any work until the entire team has started. Otherwise
    // a partial launch could leave a worker stranded at a barrier.
    try {
      for (std::size_t i = 1; i < threads; ++i) threads_.emplace_back([this] { serve(); });
    } catch (...) {
      stop();
      throw;
    }
  }
  ~WorkerPool() { stop(); }
  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  // All parts finish before returning or propagating the exception from
  // the lowest failing index. The pool can run another batch after a failure.
  void run(std::size_t count, const Work& work) {
    if (count == 0) return;
    if (count == 1) return work(0);
    std::unique_lock lock(mutex_);
    work_ = &work;
    count_ = count;
    next_ = 0;
    left_ = count;
    wake_.notify_all();
    takeParts(lock);
    done_.wait(lock, [this] { return left_ == 0; });
    work_ = nullptr;
    if (failure_) std::rethrow_exception(std::exchange(failure_, nullptr));
  }

 private:
  void stop() {
    {
      const std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_all();
    for (auto& thread : threads_) thread.join();
  }

  void serve() {
    std::unique_lock lock(mutex_);
    while (true) {
      wake_.wait(lock, [this] { return stopping_ || next_ < count_; });
      if (stopping_) return;
      takeParts(lock);
    }
  }

  void takeParts(std::unique_lock<std::mutex>& lock) {
    const Peers peers(threads_.size() + 1);
    while (next_ < count_) {
      const std::size_t part = next_++;
      const auto& work = *work_;
      lock.unlock();
      try {
        work(part);
      } catch (...) {
        lock.lock();
        if (!failure_ || part < failedPart_) {
          failedPart_ = part;
          failure_ = std::current_exception();
        }
      }
      if (!lock.owns_lock()) lock.lock();
      if (--left_ == 0) done_.notify_one();
    }
  }

  std::vector<std::thread> threads_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::condition_variable done_;
  const Work* work_ = nullptr;
  std::size_t count_ = 0;
  std::size_t next_ = 0;
  std::size_t left_ = 0;
  bool stopping_ = false;
  std::size_t failedPart_ = 0;
  std::exception_ptr failure_;
};

// Independent parts can share a bounded set of threads. Nested loops own
// their workers, so they never queue behind the parts that called them.
inline void parallelFor(std::size_t count, const WorkerPool::Work& work,
                        std::size_t limit = std::thread::hardware_concurrency()) {
  WorkerPool(std::min(count, limit)).run(count, work);
}

// For cooperating tasks, reserve one thread per participant. A task that
// throws must still release any peers waiting for it (e.g. arrive_and_drop).
inline void runTogether(std::size_t count, const WorkerPool::Work& work) {
  WorkerPool(count).run(count, work);
}

// A separate thread for work that overlaps its caller. get() propagates
// failures, and destroying the future during unwinding still joins the task.
template <typename Task>
[[nodiscard]] auto startTask(Task task) {
  return std::async(std::launch::async, [task = std::move(task)]() mutable {
    const Peers peers(3);  // the caller, and usually another task
    return task();
  });
}

// A producer signals each item when its consumer can use it. The promises
// belong to the running producer, so any unfulfilled ones break on exit,
// waking the consumer. Index zero gives the producer's error precedence.
template <typename Produce, typename Consume>
void pipeline(std::size_t count, Produce produce, Consume consume) {
  std::vector<std::promise<void>> signals(count);
  std::vector<std::future<void>> ready;
  ready.reserve(count);
  for (auto& signal : signals) ready.push_back(signal.get_future());
  runTogether(2, [&](std::size_t i) {
    if (i == 0) {
      auto output = std::move(signals);
      produce(output);
    } else {
      consume(ready);
    }
  });
}

}  // namespace silpack
