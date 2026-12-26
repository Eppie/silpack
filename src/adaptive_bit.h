#pragma once

#include <cstdint>

#include "predictor.h"

namespace xmlpack {

// Running estimate of P(bit == 1) in one context: a 22-bit probability and a 10-bit
// count of the bits seen, packed into 32 bits. The step size is about 1/count, so a
// new context learns fast and then settles.
class AdaptiveBit {
 public:
  Probability p1() const { return static_cast<Probability>(state_ >> 16); }

  void update(int bit) {
    const std::uint32_t count = state_ & 0x3FF;
    const auto p = static_cast<std::int32_t>(state_ >> 10);
    const std::int32_t target = bit ? kMaxP : kMinP;
    const float step = static_cast<float>(target - p) / (static_cast<float>(count) + kRateOffset);
    const auto next = static_cast<std::uint32_t>(p + static_cast<std::int32_t>(step));
    state_ = (next << 10) | (count < kCountLimit ? count + 1 : count);
  }

 private:
  static constexpr std::int32_t kMinP = 1 << 6;  // the smallest p that p1() can represent
  static constexpr std::int32_t kMaxP = (1 << 22) - 1;
  static constexpr float kRateOffset = 1.2f;
  static constexpr std::uint32_t kCountLimit = 20;  // lower adapts faster once settled

  std::uint32_t state_ = 1u << 31;  // p = 1/2, count = 0
};

}  // namespace xmlpack
