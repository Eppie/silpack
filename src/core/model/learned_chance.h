#pragma once

#include <algorithm>
#include <cstdint>

namespace silpack {

// How often a 1 followed in one particular situation. Used on top of another statistic, to
// find out what it is really worth.
class LearnedChance {
 public:
  LearnedChance() = default;
  explicit LearnedChance(float p) : p_(p) {}

  float p1() const { return p_; }

  /// The chance stays between `floor` and 1 - `floor`.
  void update(int bit, float floor = 1.0f / 16384) {
    p_ += (static_cast<float>(bit) - p_) / (static_cast<float>(count_) + 1.5f);
    p_ = std::clamp(p_, floor, 1.0f - floor);
    if (count_ < kCountLimit) ++count_;
  }

 private:
  static constexpr std::uint16_t kCountLimit = 1023;

  float p_ = 0.5f;
  std::uint16_t count_ = 0;
};

}  // namespace silpack
