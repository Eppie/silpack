#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

namespace silpack {

// A few threads that share very small pieces of work, down to a microsecond. Waking a thread up
// takes longer than that, so between pieces they keep watching for the next one, and only go to
// sleep when nothing comes for a while. For anything larger, use WorkerPool.
class Team {
 public:
  /// The size includes the thread that calls run().
  explicit Team(std::size_t size);
  ~Team();
  Team(const Team&) = delete;
  Team& operator=(const Team&) = delete;

  std::size_t size() const { return members_.size(); }
  /// How many processors the calling thread can use: its own, and its share of those that no thread
  /// is busy on. Only threads with a team get a share. This changes as they come and go.
  static std::size_t processorsForEach();

  /// How many shares work of that size gets at the moment, at least 1.
  std::size_t sharesFor(std::size_t nanoseconds) const {
    return std::max<std::size_t>(std::min({nanoseconds / kWorthwhile, size(), processorsForEach()}), 1);
  }

  /// Calls work(share, shares) for each share, and returns when all are done. The work must not
  /// throw, and its result must not depend on the number of shares or on who does which.
  /// `nanoseconds` is roughly how long all of it takes one thread: small work gets fewer shares.
  template <typename Work>
  void run(std::size_t nanoseconds, const Work& work) {
    const std::size_t shares = sharesFor(nanoseconds);
    if (shares <= 1) return work(std::size_t{0}, std::size_t{1});
    start(
        shares, [](const void* w, std::size_t i, std::size_t n) { (*static_cast<const Work*>(w))(i, n); },
        &work);
    work(std::size_t{0}, shares);
    finish(shares);
  }

  /// Has the second member call work() while the calling thread goes on. The team can do nothing else
  /// until await(), and the work has to stay where it is until then.
  template <typename Work>
  void entrust(const Work& work) {
    start(2, [](const void* w, std::size_t, std::size_t) { (*static_cast<const Work*>(w))(); }, &work);
  }
  /// Returns when what was entrusted last is done. If the member has not begun yet, the calling
  /// thread does it. Any thread may call this.
  void await() { finish(2); }

 private:
  using Call = void (*)(const void* work, std::size_t share, std::size_t shares);

  static constexpr std::size_t kWorthwhile = 400;  // nanoseconds for a share

  // A piece of work is known by a number that only goes up, with its number of shares in the last
  // bits.
  static constexpr int kSharesBits = 4;
  static constexpr std::uint64_t kStop = 0;  // instead of the number of shares

  void announce(std::uint64_t shares);

  void start(std::size_t shares, Call call, const void* work);
  void finish(std::size_t shares);
  void serve(std::size_t member);
  bool claim(std::size_t member, std::uint64_t piece);

  // On cache lines of its own, since different threads write them.
  struct alignas(128) Member {
    std::atomic<std::uint64_t> claimed{0};   // the last piece of which someone took this share
    std::atomic<std::uint64_t> finished{0};  // the last piece of which the member did it
  };

  // All that a member has to know about a piece, on one cache line.
  alignas(128) std::atomic<std::uint64_t> piece_{0};
  Call call_ = nullptr;
  const void* work_ = nullptr;
  alignas(128) std::atomic<std::uint32_t> sleepers_{0};
  std::atomic<std::uint32_t> wakeups_{0};
  std::vector<Member> members_;
  std::vector<std::thread> threads_;
};

/// How many threads can run at full speed. Processors that share a core count once, and those that
/// are slow to save energy do not count.
std::size_t fastProcessors();

// For waiting for something that is probably going to happen within microseconds.
class Patience {
 public:
  /// Waits for a moment. When it has taken long already, others may have the processor.
  void wait();
  /// Whether it is time to go to sleep instead.
  bool isOver() const { return waits_ >= kWaits; }

 private:
  static constexpr int kWaits = 20000;
  int waits_ = 0;
};

/// The team of the calling thread.
Team& myTeam();

/// While this exists, the calling thread has work of its own to do. Teams leave the processors of
/// such threads alone, so each gets more help as others finish.
class Busy {
 public:
  Busy();
  ~Busy();
  Busy(const Busy&) = delete;
  Busy& operator=(const Busy&) = delete;

 private:
  bool counts_;  // unless the thread was busy already
};

struct Range {
  std::size_t begin;
  std::size_t end;
};

/// A share of `count` things. All but the last begin and end at a multiple of `multiple`.
inline Range shareOf(std::size_t count, std::size_t share, std::size_t shares, std::size_t multiple = 1) {
  const std::size_t groups = (count + multiple - 1) / multiple;
  const auto at = [=](std::size_t i) { return std::min(groups * i / shares * multiple, count); };
  return {at(share), at(share + 1)};
}

}  // namespace silpack
