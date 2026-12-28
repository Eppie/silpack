#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace silpack {

// A thread that does one job at a time while its owner goes on with something
// else. To give the same result everywhere, the owner has to wait for each job
// at a fixed point of its own work.
class Assistant {
 public:
  Assistant() = default;
  ~Assistant();
  Assistant(const Assistant&) = delete;
  Assistant& operator=(const Assistant&) = delete;

  /// Call only when the last job is done. The job must not throw.
  void start(std::function<void()> job);
  /// Returns when the last job is done. Any thread may call this.
  void wait();

 private:
  void serve();

  std::mutex mutex_;
  std::condition_variable changed_;
  std::function<void()> job_;
  bool busy_ = false;
  bool stop_ = false;
  std::thread thread_;  // from the first job on
};

}  // namespace silpack
