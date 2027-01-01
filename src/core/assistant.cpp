#include "core/assistant.h"

namespace silpack {

void Assistant::start(Callback<void> job) {
  job_.run = job;
  team_.entrust(job_);
}

}  // namespace silpack
