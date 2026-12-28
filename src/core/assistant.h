#pragma once

#include <functional>

#include "core/team.h"

namespace silpack {

// A thread that does one job at a time while its owner goes on with something
// else. To give the same result everywhere, the owner has to wait for each job
// at a fixed point of its own work.
class Assistant {
 public:
  Assistant() = default;
  ~Assistant() { wait(); }
  Assistant(const Assistant&) = delete;
  Assistant& operator=(const Assistant&) = delete;

  /// Call only when the last job is done. The job must not throw.
  void start(std::function<void()> job);
  /// Returns when the last job is done. Any thread may call this.
  void wait() { team_.await(); }

 private:
  std::function<void()> job_;
  Team team_{2};  // last, so that its thread is gone before the job is
};

}  // namespace silpack
