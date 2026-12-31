#include "core/progress.h"

#include <algorithm>
#include <chrono>
#include <mutex>

#include "core/array.h"

namespace silpack::progress {

struct Monitor {
  using Clock = std::chrono::steady_clock;

  std::mutex mutex;
  Array<Stream*> streams;
  Clock::time_point start = Clock::now();
  std::size_t originalSize = 0;
  std::size_t finished = 0;  // bytes covered by streams that have ended
  bool started = false;

  void add(Stream& stream) {
    const std::lock_guard lock(mutex);
    streams.push_back(&stream);
  }

  void remove(Stream& stream) {
    const std::lock_guard lock(mutex);
    if (eraseIf(streams, [&](const auto* item) { return item == &stream; }) == 0) return;
    finished += stream.covers_;
    if (!stream.stage_) started = true;
  }

  void reset(std::size_t size) {
    const std::lock_guard lock(mutex);
    start = Clock::now();
    originalSize = size;
    finished = 0;
    started = false;
    detail::coded.store(0, std::memory_order_relaxed);
  }

  Report report() {
    // Streams register and leave under the lock, so none can disappear meanwhile.
    const std::lock_guard lock(mutex);
    Report result;
    result.seconds = std::chrono::duration<double>(Clock::now() - start).count();
    std::size_t covered = finished;
    std::size_t covers = finished;
    double left = -1;
    bool known = true;
    bool coding = false;
    for (Stream* stream : streams) {
      const auto done = std::min(stream->done_.load(std::memory_order_relaxed), stream->work_);
      if (stream->stage_) {
        result.stage = stream->stage_;
        result.stageDone = stream->work_ ? static_cast<double>(done) / static_cast<double>(stream->work_) : 1;
        continue;
      }
      covered += std::min(stream->covered_.load(std::memory_order_relaxed), stream->covers_);
      covers += stream->covers_;
      if (done == 0) {
        known = known && stream->work_ == 0;
        continue;
      }
      started = true;
      coding = coding || done < stream->work_;
      if (stream->firstSeen_ < 0) {
        stream->firstSeen_ = result.seconds;
        stream->firstDone_ = done;
      }
      // Streams run side by side, so the slowest one decides.
      const double elapsed = result.seconds - stream->firstSeen_;
      if (done >= stream->work_) {
        left = std::max(left, 0.0);
      } else if (done > stream->firstDone_ && elapsed > 1) {
        left = std::max(left, elapsed * static_cast<double>(stream->work_ - done) /
                                  static_cast<double>(done - stream->firstDone_));
      } else {
        known = false;
      }
    }
    result.started = started;
    if (coding) result.stage = nullptr;
    if (known) result.secondsLeft = left;
    result.coded = static_cast<double>(detail::coded.load(std::memory_order_relaxed));
    // Formats can rewrite a file before coding it, so scale to its original size.
    if (covers > 0) {
      result.original =
          static_cast<double>(originalSize) * static_cast<double>(covered) / static_cast<double>(covers);
    }
    return result;
  }
};

namespace {
Monitor& monitor() {
  static Monitor instance;
  return instance;
}
}  // namespace

void enable() { detail::enabled.store(true); }

void begin(std::size_t originalSize) {
  if (detail::enabled.load(std::memory_order_relaxed)) monitor().reset(originalSize);
}

Stream::Stream(std::size_t work, std::size_t covers, const char* stage)
    : work_(work), covers_(covers), stage_(stage) {
  if (detail::enabled.load(std::memory_order_relaxed)) monitor().add(*this);
}

Stream::~Stream() {
  if (detail::enabled.load(std::memory_order_relaxed)) monitor().remove(*this);
}

Report report() { return monitor().report(); }

}  // namespace silpack::progress
