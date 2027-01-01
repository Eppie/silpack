#pragma once

#include <cstddef>

#include "core/callback.h"
#include "core/team.h"

namespace silpack {

// A thread that does one job at a time while its owner goes on with something
// else. To give the same result everywhere, the owner has to wait for each job
// at a fixed point of its own work.
class Assistant {
 public:
  Assistant() = default;
  ~Assistant() { wait(); }
  // The owner can be copied when no job is running. Each copy has an assistant of its own.
  Assistant(const Assistant&) {}
  Assistant& operator=(const Assistant&) { return *this; }

  /// Call only when the last job is done. The job must not throw.
  void start(Callback<void> job);
  /// Returns when the last job is done. Any thread may call this.
  void wait() { team_.await(); }

  /// Does two things at the same time if there are processors to spare: theirs() on the assistant's
  /// thread, which must not throw, and mine() on this one. Neither may depend on the other.
  template <typename Theirs, typename Mine>
  void together(const Theirs& theirs, const Mine& mine) {
    if (Team::processorsForEach() < kEnoughProcessors) {
      theirs();
      mine();
      return;
    }
    const auto job = [&theirs] {
      const Busy busy;
      theirs();
    };
    const struct Waiting {
      Team& team;
      ~Waiting() { team.await(); }
    } waiting{team_};
    team_.entrust(job);
    mine();
  }

 private:
  static constexpr std::size_t kEnoughProcessors = 3;

  // Team borrows this address until wait(). Whichever thread claims the
  // job is counted as busy for exactly the duration of the call.
  struct Job {
    Callback<void> run;
    void operator()() const {
      const Busy busy;
      run();
    }
  } job_;
  Team team_{2};  // last, so that its thread is gone before the job is
};

}  // namespace silpack
