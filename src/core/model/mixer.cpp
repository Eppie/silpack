#include "core/model/mixer.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/model/float4.h"
#include "core/model/logistic.h"

namespace silpack {
namespace {

// Training on smaller errors than this takes time and gains nothing.
constexpr float kMinError = 0.002f;

}  // namespace

Mixer::Mixer(std::size_t inputs, std::size_t sets, float initialWeight)
    : inputs_(inputs), weights_(inputs * sets, initialWeight), timesTrained_(sets) {}

Mixer::Mixer(std::span<const float> initialWeights, std::size_t sets)
    : inputs_(initialWeights.size()), timesTrained_(sets) {
  weights_.reserve(inputs_ * sets);
  for (std::size_t i = 0; i < sets; ++i) weights_.insert(weights_.end(), initialWeights.begin(), initialWeights.end());
}

float Mixer::mix(std::span<const float> inputs, std::size_t set) {
  set_ = set;
  const float* w = &weights_[set * inputs_];
  const float* x = inputs.data();
  // Each addition has to wait for the one before it in the same sum. With eight sums, the
  // processor always has another one to work on.
  Float4 a0 = Float4::zero(), a1 = a0, a2 = a0, a3 = a0, b0 = a0, b1 = a0, b2 = a0, b3 = a0;
  std::size_t left = inputs_;
  for (; left >= 2 * kLanes; left -= 2 * kLanes, w += 2 * kLanes, x += 2 * kLanes) {
    a0 = a0.plusProduct(Float4::load(w), Float4::load(x));
    a1 = a1.plusProduct(Float4::load(w + 4), Float4::load(x + 4));
    a2 = a2.plusProduct(Float4::load(w + 8), Float4::load(x + 8));
    a3 = a3.plusProduct(Float4::load(w + 12), Float4::load(x + 12));
    b0 = b0.plusProduct(Float4::load(w + 16), Float4::load(x + 16));
    b1 = b1.plusProduct(Float4::load(w + 20), Float4::load(x + 20));
    b2 = b2.plusProduct(Float4::load(w + 24), Float4::load(x + 24));
    b3 = b3.plusProduct(Float4::load(w + 28), Float4::load(x + 28));
  }
  if (left > 0) {
    a0 = a0.plusProduct(Float4::load(w), Float4::load(x));
    a1 = a1.plusProduct(Float4::load(w + 4), Float4::load(x + 4));
    a2 = a2.plusProduct(Float4::load(w + 8), Float4::load(x + 8));
    a3 = a3.plusProduct(Float4::load(w + 12), Float4::load(x + 12));
  }
  std::array<float, 4> sums;
  (((a0 + b0) + (a1 + b1)) + ((a2 + b2) + (a3 + b3))).store(sums.data());
  const float sum = (sums[0] + sums[1]) + (sums[2] + sums[3]);

  const float result = std::clamp(sum, -kMaxLogit, kMaxLogit);
  p_ = logistic(result);
  return result;
}

void Mixer::update(std::span<const float> inputs, int bit, float learningRate) {
  const float error = static_cast<float>(bit) - p_;
  if (std::abs(error) < kMinError) return;
  ++timesTrained_[set_];
  const Float4 step = Float4::all(error * learningRate);
  float* const w = &weights_[set_ * inputs_];
  const float* const x = inputs.data();
  for (std::size_t i = 0; i < inputs_; i += 4) {
    Float4::load(w + i).plusProduct(step, Float4::load(x + i)).store(w + i);
  }
}

}  // namespace silpack
