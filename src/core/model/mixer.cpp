#include "core/model/mixer.h"

#include <algorithm>
#include <cmath>

#include "core/attributes.h"
#include "core/model/float32x16.h"
#include "core/model/stretch_squash.h"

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

SILPACK_HOT_PATH float Mixer::mix(std::span<const float> inputs, std::size_t set) {
  set_ = set;
  if (!isReady_[set]) {
    std::copy(initialWeights_.begin(), initialWeights_.end(), &weights_[set * inputs_]);
    isReady_[set] = 1;
  }
  const float* const weights = &weights_[set * inputs_];
  const float total = inputs_ == kLanes ? dotProduct(weights, inputs.data(), kLanes)
                                        : dotProduct(weights, inputs.data(), inputs_);
  const float result = std::clamp(total, -kMaxLogOdds, kMaxLogOdds);
  p_ = squash(result);
  return result;
}

float Mixer::inputScale(std::span<const float> inputs) {
  // Preserve the original step at an energy of 500 and cap amplification at 1.5.
  return 1500.0f / (1000.0f + dotProduct(inputs.data(), inputs.data(), inputs.size()));
}

void Mixer::update(std::span<const float> inputs, int bit, float learningRate, float feedbackFraction,
                   float combined) {
  const float prediction = p_ + feedbackFraction * (combined - p_);
  const float error = static_cast<float>(bit) - prediction;
  if (std::abs(error) < kMinError) return;
  ++timesTrained_[set_];
  const Float32x16 step = Float32x16::all(error * learningRate);
  float* const w = &weights_[set_ * inputs_];
  const float* const x = inputs.data();
  for (std::size_t i = 0; i < inputs_; i += kLanes) {
    Float32x16::load(w + i).plusProduct(step, Float32x16::load(x + i)).store(w + i);
  }
}

}  // namespace silpack
