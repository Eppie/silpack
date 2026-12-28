#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

// Optional reporting for long runs. The coders write these counters and never read them,
// so reporting cannot change a bitstream. The counters cover the whole process: report on
// one compress() or decompress() at a time.
namespace silpack::progress {

namespace detail {
inline std::atomic<bool> enabled = false;
inline std::atomic<std::int64_t> coded = 0;
}  // namespace detail

/// Collect progress from now on. Call before starting any work.
void enable();

/// Start over, for a file of this original size.
void begin(std::size_t originalSize);

/// Count compressed bytes, in either direction. An embedded stream passes through a coder
/// twice, so whoever copies it subtracts its size.
inline void addCoded(std::int64_t bytes) {
  if (detail::enabled.load(std::memory_order_relaxed))
    detail::coded.fetch_add(bytes, std::memory_order_relaxed);
}

// A piece of work of known size, and how much of it is done. Several can run at the same
// time. Create a stream as early as its size is known, even if its work starts later: until
// then, the time left is unknown.
class Stream {
 public:
  /// `work` sets the pace. `covers` is how many bytes of input that work accounts for.
  explicit Stream(std::size_t work) : Stream(work, work, nullptr) {}
  Stream(std::size_t work, std::size_t covers) : Stream(work, covers, nullptr) {}
  /// A stage that prepares for coding, such as training. Reported while nothing is being coded.
  Stream(std::size_t work, const char* stage) : Stream(work, 0, stage) {}
  ~Stream();
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;

  /// One thread at a time.
  void advance(std::size_t work = 1) { advance(work, work); }
  void advance(std::size_t work, std::size_t covered) {
    done_.store(done_.load(std::memory_order_relaxed) + work, std::memory_order_relaxed);
    covered_.store(covered_.load(std::memory_order_relaxed) + covered, std::memory_order_relaxed);
  }

 private:
  friend struct Monitor;
  Stream(std::size_t work, std::size_t covers, const char* stage);

  const std::size_t work_;
  const std::size_t covers_;
  const char* const stage_;
  std::atomic<std::size_t> done_ = 0;
  std::atomic<std::size_t> covered_ = 0;
  // Only for the monitor: when it first saw this stream move, and how far it was.
  double firstSeen_ = -1;
  std::size_t firstDone_ = 0;
};

struct Report {
  double seconds = 0;           // since begin()
  double secondsLeft = -1;      // negative if unknown
  double original = 0;          // bytes of the original file accounted for so far
  double coded = 0;             // the compressed bytes for them
  const char* stage = nullptr;  // the preparation under way, if nothing is being coded
  double stageDone = 0;         // from 0 to 1
  bool started = false;         // whether any coding has begun
};
Report report();

}  // namespace silpack::progress
