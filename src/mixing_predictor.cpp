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

MixingPredictor::MixingPredictor(std::vector<std::unique_ptr<Predictor>> inputs)
    : inputs_(std::move(inputs)),
      logits_(inputs_.size()),
      weights_(inputs_.size(), kInitialWeight) {
  mix();
}

Probability MixingPredictor::p1() const {
  return static_cast<Probability>(std::clamp(p_ * 65536.0f, 1.0f, 65535.0f));
}

void MixingPredictor::update(int bit) {
  const float error = static_cast<float>(bit) - p_;
  for (std::size_t i = 0; i < inputs_.size(); ++i) {
    weights_[i] += kLearningRate * error * logits_[i];
    inputs_[i]->update(bit);
  }
  mix();
}

void MixingPredictor::mix() {
  float sum = 0.0f;
  for (std::size_t i = 0; i < inputs_.size(); ++i) {
    logits_[i] = logit(inputs_[i]->p1());
    sum += weights_[i] * logits_[i];
  }
  p_ = logistic(sum);
}

}  // namespace xmlpack
