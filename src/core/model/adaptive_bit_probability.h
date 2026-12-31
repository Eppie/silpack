#pragma once

#include <algorithm>
#include <cstdint>

namespace silpack {

// How often a 1 followed in one particular situation. Used on top of another statistic, to
// find out what it is really worth.
//
// There are millions of these, and the processor spends more time waiting for them than it does
// calculating. So both numbers share 32 bits.
class AdaptiveBitProbability {
 public:
  AdaptiveBitProbability() = default;
  explicit AdaptiveBitProbability(float p) : bits_(pack(std::min(p, 1.0f - 1.0f / kScale), 0)) {}

  float p1() const { return static_cast<float>(bits_ >> kCountBits) * (1.0f / kScale); }

  /// The chance stays between `floor` and 1 - `floor`.
  void update(int bit, float floor = 1.0f / 16384) {
    const std::uint32_t count = bits_ & kCountLimit;
    float p = p1();
    p += (static_cast<float>(bit) - p) / (static_cast<float>(count) + 1.5f);
    bits_ = pack(std::clamp(p, floor, 1.0f - floor), count + (count < kCountLimit));
  }

 private:
  static constexpr int kCountBits = 10;
  static constexpr std::uint32_t kCountLimit = (1u << kCountBits) - 1;
  static constexpr float kScale = 1u << (32 - kCountBits);

  static std::uint32_t pack(float p, std::uint32_t count) {
    return static_cast<std::uint32_t>(p * kScale + 0.5f) << kCountBits | count;
  }

  std::uint32_t bits_ = 1u << 31;  // the chance, then how often it was updated
};

}  // namespace silpack
