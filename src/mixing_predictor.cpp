#include "mixing_predictor.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace xmlpack {
namespace {

constexpr float kInitialWeight = 0.3f;
constexpr float kLearningRate = 0.002f;

float logit(Probability p1) {
  const float p = static_cast<float>(p1) / 65536.0f;
  return std::log(p / (1.0f - p));
}

float logistic(float x) { return 1.0f / (1.0f + std::exp(-x)); }

}  // namespace

MixingPredictor::MixingPredictor(std::vector<std::unique_ptr<Predictor>> inputs,
                                 std::unique_ptr<WeightSelector> selector)
    : inputs_(std::move(inputs)),
      logits_(inputs_.size()),
      selector_(std::move(selector)),
      weightSets_(selector_->setCount(), std::vector<float>(inputs_.size(), kInitialWeight)) {
  mix();
}

Probability MixingPredictor::p1() const {
  return static_cast<Probability>(std::clamp(p_ * 65536.0f, 1.0f, 65535.0f));
}

void MixingPredictor::update(int bit) {
  const float error = static_cast<float>(bit) - p_;
  std::vector<float>& weights = weightSets_[currentSet_];
  for (std::size_t i = 0; i < inputs_.size(); ++i) {
    weights[i] += kLearningRate * error * logits_[i];
    inputs_[i]->update(bit);
  }

  partialByte_ = partialByte_ << 1 | static_cast<std::uint32_t>(bit);
  if (partialByte_ >= 256) {
    currentSet_ = selector_->next(static_cast<std::uint8_t>(partialByte_));
    partialByte_ = 1;
  }
  mix();
}

void MixingPredictor::mix() {
  const std::vector<float>& weights = weightSets_[currentSet_];
  float sum = 0.0f;
  for (std::size_t i = 0; i < inputs_.size(); ++i) {
    logits_[i] = logit(inputs_[i]->p1());
    sum += weights[i] * logits_[i];
  }
  p_ = logistic(sum);
}

}  // namespace xmlpack
