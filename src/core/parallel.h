#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "core/memory.h"
#include "core/team.h"

namespace silpack {

// Reuse threads for repeated training batches. One caller at a time, with
// the calling thread participating. Store results by index, never by finish order.
//
// Between batches, the threads keep watching for the next one for a while before they sleep,
// since waking them up can take longer than a small batch.
class WorkerPool {
 public:
  using Work = std::function<void(std::size_t)>;

  explicit WorkerPool(std::size_t threads);
  ~WorkerPool();
  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  // All parts finish before returning or propagating the exception from
  // the lowest failing index. The pool can run another batch after a failure.
  void run(std::size_t count, const Work& work);

 private:
  static constexpr std::uint64_t kClosed = 0;  // instead of the number of a batch
  static constexpr std::uint64_t kStop = ~std::uint64_t{0};

  void open(std::uint64_t batch);
  void serve();
  void takeParts();
  void stop();

  // The batch that threads may join. Before anything about it changes, it is closed and
  // everyone has left.
  alignas(kCacheLine) std::atomic<std::uint64_t> batch_{kClosed};
  const Work* work_ = nullptr;
  std::size_t count_ = 0;
  std::uint64_t batches_ = 0;
  alignas(kCacheLine) std::atomic<std::size_t> next_{0};
  alignas(kCacheLine) std::atomic<std::size_t> inside_{0};  // how many threads take parts
  std::atomic<std::uint32_t> sleepers_{0};
  std::atomic<std::uint32_t> wakeups_{0};
  std::mutex mutex_;  // for the failure
  std::size_t failedPart_ = 0;
  std::exception_ptr failure_;
  std::vector<std::thread> threads_;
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
    const Busy busy;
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
