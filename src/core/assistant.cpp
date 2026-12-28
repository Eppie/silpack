#include "core/assistant.h"

#include <utility>

#include "core/team.h"

namespace silpack {
Assistant::~Assistant() {
  if (!thread_.joinable()) return;
  {
    const std::lock_guard lock(mutex_);
    stop_ = true;
  }
  changed_.notify_all();
  thread_.join();
}

void Assistant::start(std::function<void()> job) {
  {
    const std::lock_guard lock(mutex_);
    job_ = std::move(job);
    busy_ = true;
  }
  if (thread_.joinable())
    changed_.notify_all();
  else
    thread_ = std::thread([this] { serve(); });
}

void Assistant::wait() {
  std::unique_lock lock(mutex_);
  changed_.wait(lock, [this] { return !busy_; });
}

void Assistant::serve() {
  std::unique_lock lock(mutex_);
  while (true) {
    changed_.wait(lock, [this] { return busy_ || stop_; });
    if (!busy_) return;
    lock.unlock();
    {
      const Busy busy;
      job_();
    }
    lock.lock();
    busy_ = false;
    changed_.notify_all();
  }
}

}  // namespace silpack
