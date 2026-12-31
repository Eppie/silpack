#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace silpack::mr {

// The distribution of prediction errors, divided by the size that is expected of them. It is
// learned along the way. The bins cover all numbers: they get wider with the distance from 0.
class ResidualHistogram {
 public:
  ResidualHistogram();

  /// The chance that an error is less than `x`.
  float cdf(float x) const {
    const float position = toBins(x);
    const auto bin = std::min(static_cast<std::size_t>(position), kBins - 1);
    const float rest = position - static_cast<float>(bin);
    return cdf_[bin] + (cdf_[bin + 1] - cdf_[bin]) * rest;
  }

  /// Learns that an error was from `low` to `high`.
  void learn(float low, float high);

 private:
  static constexpr std::size_t kBins = 64;

  static float toBins(float x) { return (x / (1.0f + std::abs(x)) + 1.0f) * (kBins / 2); }
  void rebuildCdf();

  std::array<float, kBins> weights_;
  std::array<float, kBins + 1> cdf_;
  float total_ = 0.0f;
};

}  // namespace silpack::mr
