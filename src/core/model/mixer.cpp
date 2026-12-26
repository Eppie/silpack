#include "core/model/mixer.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/model/logistic.h"

namespace silpack {

// Both loops use fused multiply-add explicitly, and the sum is kept in separate lanes.
// That way the compiler can vectorize them without being allowed to change the result.

Mixer::Mixer(std::size_t inputs, std::size_t sets, float initialWeight)
    : inputs_(inputs), weights_(inputs * sets, initialWeight), timesTrained_(sets) {}

float Mixer::mix(std::span<const float> inputs, std::size_t set) {
  set_ = set;
  const float* const weights = &weights_[set * inputs_];
  const float* const values = inputs.data();
  std::array<float, kLanes> sums{};
  for (std::size_t i = 0; i < inputs_; i += kLanes) {
    for (std::size_t lane = 0; lane < kLanes; ++lane) {
      sums[lane] = std::fma(weights[i + lane], values[i + lane], sums[lane]);
    }
  }
  float sum = 0.0f;
  for (const float part : sums) sum += part;

  const float result = std::clamp(sum, -kMaxLogit, kMaxLogit);
  p_ = logistic(result);
  return result;
}

void Mixer::update(std::span<const float> inputs, int bit, float learningRate) {
  ++timesTrained_[set_];
  const float step = (static_cast<float>(bit) - p_) * learningRate;
  float* const weights = &weights_[set_ * inputs_];
  const float* const values = inputs.data();
  for (std::size_t i = 0; i < inputs_; ++i) weights[i] = std::fma(step, values[i], weights[i]);
}

}  // namespace silpack
