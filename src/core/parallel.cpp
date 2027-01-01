#include "core/parallel.h"

#include <future>

#include "core/fail.h"

namespace silpack {

WorkerPool::WorkerPool(std::size_t threads) {
#if defined(__cpp_exceptions)
  try {
#endif
    for (std::size_t i = 1; i < threads; ++i) threads_.emplace_back([this] { serve(); });
#if defined(__cpp_exceptions)
  } catch (...) {
    stop();
    throw;
  }
#endif
}

WorkerPool::~WorkerPool() { stop(); }

void WorkerPool::stop() {
  open(kStop);
  for (std::thread& thread : threads_) thread.join();
}

void WorkerPool::open(std::uint64_t batch) {
  // Either this sees a thread that is about to sleep, or that thread sees the batch.
  batch_.store(batch);
  if (sleepers_.load() == 0) return;
  wakeups_.fetch_add(1);
  wakeups_.notify_all();
}

void WorkerPool::run(std::size_t count, const Work& work) {
  if (count == 0) return;
  if (count == 1) return work(0);
  work_ = &work;
  count_ = count;
  next_.store(0, std::memory_order_relaxed);
  open(++batches_);
  takeParts();
  // All parts are taken. Whoever has not joined yet is too late, and the others finish theirs.
  batch_.store(kClosed);
  Patience patience;
  while (const std::size_t left = inside_.load()) {
    if (patience.isOver())
      inside_.wait(left);
    else
      patience.wait();
  }
  work_ = nullptr;
#if defined(__cpp_exceptions)
  if (failure_) std::rethrow_exception(std::exchange(failure_, nullptr));
#endif
}

void WorkerPool::serve() {
  std::uint64_t seen = kClosed;
  while (true) {
    std::uint64_t batch = batch_.load();
    for (Patience patience; (batch == seen || batch == kClosed) && !patience.isOver();) {
      patience.wait();
      batch = batch_.load();
    }
    if (batch == kStop) return;
    if (batch == seen || batch == kClosed) {
      const std::uint32_t before = wakeups_.load();
      sleepers_.fetch_add(1);
      const std::uint64_t now = batch_.load();
      if (now == seen || now == kClosed) wakeups_.wait(before);
      sleepers_.fetch_sub(1);
      continue;
    }
    // Once inside, the batch stays as it is, unless it was closed just before.
    inside_.fetch_add(1);
    if (batch_.load() == batch) {
      seen = batch;
      takeParts();
    }
    inside_.fetch_sub(1);
    inside_.notify_one();
  }
}

void WorkerPool::takeParts() {
  const Busy busy;
  for (std::size_t part; (part = next_.fetch_add(1, std::memory_order_relaxed)) < count_;) {
#if defined(__cpp_exceptions)
    try {
#endif
      (*work_)(part);
#if defined(__cpp_exceptions)
    } catch (...) {
      const std::lock_guard lock(mutex_);
      if (!failure_ || part < failedPart_) {
        failedPart_ = part;
        failure_ = std::current_exception();
      }
    }
#endif
  }
}

void Completion::finish() {
  if (state_.load(std::memory_order_relaxed) != State::kPending)
    failAs<std::future_error>("task finished twice", std::future_errc::promise_already_satisfied);
  state_.store(State::kReady, std::memory_order_release);
  state_.notify_all();
}

void Completion::cancelIfPending() {
  // Only the producer can change the state.
  if (state_.load(std::memory_order_relaxed) != State::kPending) return;
  state_.store(State::kCancelled, std::memory_order_release);
  state_.notify_all();
}

void Completion::wait() const {
  state_.wait(State::kPending, std::memory_order_acquire);
  if (state_.load(std::memory_order_relaxed) == State::kCancelled)
    failAs<std::future_error>("task cancelled", std::future_errc::broken_promise);
}

AnyTask::AnyTask(std::unique_ptr<Job> job) : job_(std::move(job)) {
  thread_ = std::thread([&job = *job_] {
    const Busy busy;
#if defined(__cpp_exceptions)
    try {
#endif
      job.run();
#if defined(__cpp_exceptions)
    } catch (...) {
      job.failure = std::current_exception();
    }
#endif
    job.done.finish();
  });
}

AnyTask& AnyTask::operator=(AnyTask&& other) noexcept {
  if (this == &other) return *this;
  if (thread_.joinable()) thread_.join();
  thread_ = std::move(other.thread_);
  job_ = std::move(other.job_);
  return *this;
}

AnyTask::~AnyTask() {
  if (thread_.joinable()) thread_.join();
}

void AnyTask::await() const {
  if (!job_) failAs<std::future_error>("empty task", std::future_errc::no_state);
  job_->done.wait();
#if defined(__cpp_exceptions)
  if (job_->failure) std::rethrow_exception(job_->failure);
#endif
}

}  // namespace silpack
