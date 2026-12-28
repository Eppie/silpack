#include "core/assistant.h"

#include <utility>

namespace silpack {

void Assistant::start(std::function<void()> job) {
  job_ = [job = std::move(job)] {
    const Busy busy;
    job();
  };
  team_.entrust(job_);
}

}  // namespace silpack
