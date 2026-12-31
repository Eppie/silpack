#pragma once

#include <array>
#include <cstddef>

namespace silpack::mr {

// A distribution that is the sum of eight bell curves. A neural network can describe any of
// them with three numbers for each curve: its weight, its center, and its width.
class LogisticMixture {
 public:
  static constexpr std::size_t kComponents = 8;
  static constexpr std::size_t kParameters = 32;  // the last 8 are not used

  LogisticMixture() = default;
  /// The parameters are relative to a `center` and a `unit` of length.
  LogisticMixture(const float* parameters, float center, float unit);

  /// The chance of less than `x`.
  float cdf(float x) const;

  /// For a pixel that turned out to be `value`: how the parameters change the number of nats that
  /// it takes to code it.
  static void findSlopes(const float* parameters, float center, float unit, float value, float* slopes);

 private:
  std::array<float, kComponents> weights_{};
  std::array<float, kComponents> centers_{};
  std::array<float, kComponents> inverseScales_{};
};

}  // namespace silpack::mr
