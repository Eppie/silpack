#include "core/model/mixer.h"

#include <algorithm>
#include <cmath>

#include "core/model/float16.h"
#include "core/model/logistic.h"

namespace silpack {
namespace {

// Training on smaller errors than this takes time and gains nothing.
constexpr float kMinError = 0.002f;

}  // namespace

Mixer::Mixer(std::size_t inputs, std::size_t sets, float initialWeight)
    : inputs_(inputs),
      initialWeights_(inputs, initialWeight),
      weights_(makeZeroed<float>(inputs * sets)),
      isReady_(sets),
      timesTrained_(sets) {}

Mixer::Mixer(std::span<const float> initialWeights, std::size_t sets)
    : inputs_(initialWeights.size()),
      initialWeights_(initialWeights.begin(), initialWeights.end()),
      weights_(makeZeroed<float>(inputs_ * sets)),
      isReady_(sets),
      timesTrained_(sets) {}

Mixer::Mixer(const Mixer& other)
    : inputs_(other.inputs_),
      initialWeights_(other.initialWeights_),
      weights_(makeZeroed<float>(other.inputs_ * other.isReady_.size())),
      isReady_(other.isReady_),
      timesTrained_(other.timesTrained_),
      set_(other.set_),
      p_(other.p_) {
  for (std::size_t set = 0; set < isReady_.size(); ++set) {
    if (isReady_[set]) std::copy_n(&other.weights_[set * inputs_], inputs_, &weights_[set * inputs_]);
  }
}

Mixer& Mixer::operator=(Mixer other) noexcept {
  std::swap(inputs_, other.inputs_);
  std::swap(initialWeights_, other.initialWeights_);
  std::swap(weights_, other.weights_);
  std::swap(isReady_, other.isReady_);
  std::swap(timesTrained_, other.timesTrained_);
  std::swap(set_, other.set_);
  std::swap(p_, other.p_);
  return *this;
}

float Mixer::mix(std::span<const float> inputs, std::size_t set) {
  set_ = set;
  if (!isReady_[set]) {
    std::copy(initialWeights_.begin(), initialWeights_.end(), &weights_[set * inputs_]);
    isReady_[set] = 1;
  }
  const float* w = &weights_[set * inputs_];
  const float* x = inputs.data();
  // Each addition has to wait for the one before it in the same sum. With several sums, the
  // processor always has another one to work on.
  Float16 a = Float16::zero(), b = a;
  std::size_t left = inputs_;
  for (; left >= 2 * kLanes; left -= 2 * kLanes, w += 2 * kLanes, x += 2 * kLanes) {
    a = a.plusProduct(Float16::load(w), Float16::load(x));
    b = b.plusProduct(Float16::load(w + kLanes), Float16::load(x + kLanes));
  }
  if (left > 0) a = a.plusProduct(Float16::load(w), Float16::load(x));
  const float total = sum(sumOfQuarters(a + b));

  const float result = std::clamp(total, -kMaxLogit, kMaxLogit);
  p_ = logistic(result);
  return result;
}

void Mixer::update(std::span<const float> inputs, int bit, float learningRate) {
  const float error = static_cast<float>(bit) - p_;
  if (std::abs(error) < kMinError) return;
  ++timesTrained_[set_];
  const Float16 step = Float16::all(error * learningRate);
  float* const w = &weights_[set_ * inputs_];
  const float* const x = inputs.data();
  for (std::size_t i = 0; i < inputs_; i += kLanes) {
    Float16::load(w + i).plusProduct(step, Float16::load(x + i)).store(w + i);
  }
}

}  // namespace silpack
