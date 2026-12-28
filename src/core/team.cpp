#include "core/team.h"

#include <algorithm>
#include <cstdint>

#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

namespace silpack {
namespace {

constexpr int kSpins = 20000;  // looks before letting others have the processor
constexpr std::size_t kMaxTeam = 4;

// Two logical processors often share one core.
const std::size_t kProcessors = std::max(std::thread::hardware_concurrency() / 2, 1u);
std::atomic<std::size_t> busyThreads{0};
thread_local bool isBusy = false;

void relax() {
#if defined(__x86_64__) || defined(__i386__)
  _mm_pause();
#elif defined(__aarch64__)
  __asm__ __volatile__("isb");
#endif
}

}  // namespace

Busy::Busy() : counts_(!isBusy) {
  if (!counts_) return;
  isBusy = true;
  busyThreads.fetch_add(1, std::memory_order_relaxed);
}

Busy::~Busy() {
  if (!counts_) return;
  isBusy = false;
  busyThreads.fetch_sub(1, std::memory_order_relaxed);
}

std::size_t Team::processorsForEach() {
  return kProcessors / std::max<std::size_t>(busyThreads.load(std::memory_order_relaxed), 1);
}

Team& myTeam() {
  thread_local Team team(std::min(kProcessors, kMaxTeam));
  return team;
}

Team::Team(std::size_t size) : members_(std::clamp<std::size_t>(size, 1, (1u << kSharesBits) - 1)) {}

Team::~Team() {
  announce(kStop);
  for (std::thread& thread : threads_) thread.join();
}

void Team::announce(std::uint64_t shares) {
  const std::uint64_t number = (piece_.load(std::memory_order_relaxed) >> kSharesBits) + 1;
  // Either this sees a member that is about to sleep, or that member sees the new piece.
  piece_.store(number << kSharesBits | shares);
  if (sleepers_.load() == 0) return;
  wakeups_.fetch_add(1);
  wakeups_.notify_all();
}

void Team::start(std::size_t shares, Call call, const void* work) {
  if (threads_.empty()) {
    for (std::size_t member = 1; member < members_.size(); ++member)
      threads_.emplace_back([this, member] { serve(member); });
  }
  call_ = call;
  work_ = work;
  announce(shares);
}

bool Team::claim(std::size_t member, std::uint64_t piece) {
  // A member that comes late can still be looking at an earlier piece.
  std::atomic<std::uint64_t>& claimed = members_[member].claimed;
  std::uint64_t last = claimed.load(std::memory_order_relaxed);
  while (last < piece) {
    if (claimed.compare_exchange_weak(last, piece, std::memory_order_acq_rel, std::memory_order_relaxed))
      return true;
  }
  return false;
}

void Team::finish(std::size_t shares) {
  const std::uint64_t piece = piece_.load(std::memory_order_relaxed);
  // Do what nobody has begun yet, which happens when a member is asleep or has no processor.
  for (std::size_t i = shares; i-- > 1;) {
    if (claim(i, piece)) {
      call_(work_, i, shares);
      members_[i].finished.store(piece, std::memory_order_relaxed);
    }
  }
  for (std::size_t i = 1; i < shares; ++i) {
    for (int spin = 0; members_[i].finished.load(std::memory_order_acquire) != piece; ++spin) {
      if (spin < kSpins)
        relax();
      else
        std::this_thread::yield();
    }
  }
}

void Team::serve(std::size_t member) {
  std::uint64_t seen = 0;
  while (true) {
    std::uint64_t piece = piece_.load(std::memory_order_acquire);
    for (int i = 0; piece == seen && i < kSpins; ++i) {
      relax();
      piece = piece_.load(std::memory_order_acquire);
    }
    if (piece == seen) {
      const std::uint32_t before = wakeups_.load();
      sleepers_.fetch_add(1);
      if (piece_.load() == seen) wakeups_.wait(before);
      sleepers_.fetch_sub(1);
      continue;
    }
    seen = piece;
    const std::size_t shares = piece & ((1u << kSharesBits) - 1);
    if (shares == kStop) return;
    // Until a share that was claimed is finished, the piece stays the current one.
    if (member < shares && claim(member, piece)) {
      call_(work_, member, shares);
      members_[member].finished.store(piece, std::memory_order_release);
    }
  }
}

}  // namespace silpack
