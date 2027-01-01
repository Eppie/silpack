#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>

#include "core/array.h"
#include "core/callback.h"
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
  using Work = FunctionRef<void(std::size_t)>;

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
#if defined(__cpp_exceptions)
  std::mutex mutex_;  // for the failure
  std::size_t failedPart_ = 0;
  std::exception_ptr failure_;
#endif
  Array<std::thread> threads_;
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

// A single writer publishes completed work to one or more readers. The owner
// keeps this signal and its associated data alive until every reader finishes.
class Completion {
 public:
  void finish();
  void wait() const;
  void cancelIfPending();

 private:
  enum class State : std::uint32_t { kPending, kReady, kCancelled };
  std::atomic<State> state_{State::kPending};
};

// Own the worker thread and its state independently of the result type.
class AnyTask {
 public:
  AnyTask() = default;
  AnyTask(AnyTask&& other) noexcept = default;
  AnyTask& operator=(AnyTask&& other) noexcept;
  ~AnyTask();

  /// Whether there is anything to wait for, even if it is done.
  bool isStarted() const { return job_ != nullptr; }

 protected:
  struct Job {
    virtual ~Job() = default;
    virtual void run() = 0;

#if defined(__cpp_exceptions)
    std::exception_ptr failure;
#endif
    Completion done;
  };
  explicit AnyTask(std::unique_ptr<Job> job);
  /// Returns when the job is done, or throws what it threw. Any thread may call this.
  void await() const;

  std::unique_ptr<Job> job_;

 private:
  std::thread thread_;
};

// Work on a separate thread that overlaps its caller. get() propagates failures, and destroying the
// task still waits for its thread.
template <typename Result>
class Task : private AnyTask {
 public:
  using AnyTask::isStarted;
  Task() = default;
  template <typename Work>
  explicit Task(Work work) : AnyTask(std::make_unique<JobFor<Work>>(std::move(work))) {}

  /// The result stays here, and any thread may ask for it.
  const Result& get() const {
    await();
    return *static_cast<const JobWithResult&>(*job_).result;
  }

 private:
  struct JobWithResult : Job {
    std::optional<Result> result;
  };
  template <typename Work>
  struct JobFor : JobWithResult {
    explicit JobFor(Work w) : work(std::move(w)) {}
    void run() override { this->result.emplace(work()); }
    Work work;
  };
};

template <>
class Task<void> : private AnyTask {
 public:
  using AnyTask::isStarted;
  Task() = default;
  template <typename Work>
  explicit Task(Work work) : AnyTask(std::make_unique<JobFor<Work>>(std::move(work))) {}

  void get() const { await(); }

 private:
  template <typename Work>
  struct JobFor : Job {
    explicit JobFor(Work w) : work(std::move(w)) {}
    void run() override { work(); }
    Work work;
  };
};

template <typename Work>
[[nodiscard]] auto startTask(Work work) {
  return Task<std::invoke_result_t<Work&>>(std::move(work));
}

// Each item is available as soon as the producer signals it. If the producer
// exits early, wake the consumer for every missing item. Index zero gives
// the original producer error precedence over any cancellation.
template <typename Produce, typename Consume>
void pipeline(std::size_t count, Produce produce, Consume consume) {
  auto signals = std::make_unique<Completion[]>(count);
  runTogether(2, [&](std::size_t i) {
    if (i == 0) {
      struct Close {
        std::span<Completion> all;
        ~Close() {
          for (auto& item : all) item.cancelIfPending();
        }
      } close{{signals.get(), count}};
      auto output = close.all;
      produce(output);
    } else {
      std::span<const Completion> ready(signals.get(), count);
      consume(ready);
    }
  });
}

}  // namespace silpack
