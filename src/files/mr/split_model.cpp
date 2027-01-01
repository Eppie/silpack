#include "files/mr/split_model.h"

#include <algorithm>

#include "core/model/stretch_squash.h"

namespace silpack::mr {
namespace {

constexpr float kBias = 0.3f;
constexpr float kRate = 0.002f;
constexpr float kDetailedRate = 0.003f;
constexpr float kNewSetBoost = 6.0f;   // extra rate for weights that had little training
constexpr float kNewSetFade = 300.0f;  // splits
constexpr float kLastRate = 0.001f;
constexpr float kApmWeight = 0.4f;
constexpr float kMinProbability = 1e-6f;

std::size_t roundUp(std::size_t n) { return (n + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes; }

}  // namespace

SplitModel::SplitModel(std::size_t opinions)
    : opinions_(opinions),
      inputs_(roundUp(opinions + 1)),
      mixers_{Mixer(inputs_.size(), kNodes, 1.0f / static_cast<float>(opinions)),
              Mixer(inputs_.size(), kNodes * kErrorLevels, 1.0f / static_cast<float>(opinions)),
              Mixer(inputs_.size(), kNodes * kBrightnessLevels, 1.0f / static_cast<float>(opinions))},
      lastMixer_(results_.size(), kNodes, 1.0f / 3),
      apm_(kNodes * kErrorLevels) {
  inputs_[opinions] = kBias;
}

void SplitModel::begin(const Situation& at) {
  results_[0] = mixers_[0].mix(inputs_, at.node);
  results_[1] = mixers_[1].mix(inputs_, at.node * kErrorLevels + at.errorLevel);
  results_[2] = mixers_[2].mix(inputs_, at.node * kBrightnessLevels + at.brightness);
  const float blend = lastMixer_.mix(results_, at.node);
  const float mappedProbability = apm_.predict(blend, at.node * kErrorLevels + at.errorLevel);
  p_ = std::clamp(lastMixer_.probability() * (1.0f - kApmWeight) + mappedProbability * kApmWeight,
                  kMinProbability, 1.0f - kMinProbability);
}

void SplitModel::update(int bit) {
  for (std::size_t i = 0; i < mixers_.size(); ++i) {
    const auto trained = static_cast<float>(mixers_[i].timesTrained());
    const float rate = i == 0 ? kRate : kDetailedRate;
    mixers_[i].update(inputs_, bit, rate * (1.0f + kNewSetBoost / (1.0f + trained / kNewSetFade)));
  }
  lastMixer_.update(results_, bit, kLastRate);
  apm_.update(bit);
}

}  // namespace silpack::mr
