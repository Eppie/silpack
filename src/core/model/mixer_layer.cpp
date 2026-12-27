#include "core/model/mixer_layer.h"

#include <utility>

namespace silpack {
namespace {

using Detail = Aspect::Detail;

constexpr float kNewSetFade = 5000.0f;  // bits

/// How many situations a detail tells apart.
std::size_t detailCount(Detail detail) {
  switch (detail) {
    case Detail::kNone: return 1;
    case Detail::kPosition: return 8;
    case Detail::kBitsSoFar: return 256;
    case Detail::kMatch: return 3;
    case Detail::kMatchAndPosition: return 3 * 8;
    case Detail::kMatchAndBitsSoFar: return 3 * 256;
  }
  return 1;
}

std::size_t detailValue(Detail detail, const BitPosition& at) {
  switch (detail) {
    case Detail::kNone: return 0;
    case Detail::kPosition: return at.bitsSeen;
    case Detail::kBitsSoFar: return at.partialByte;
    case Detail::kMatch: return at.matched;
    case Detail::kMatchAndPosition: return at.matched * 8 + at.bitsSeen;
    case Detail::kMatchAndBitsSoFar: return at.matched * 256 + at.partialByte;
  }
  return 0;
}

}  // namespace

MixerLayer::MixerLayer(std::vector<Aspect> aspects, std::size_t inputs, float initialWeight)
    : aspects_(std::move(aspects)),
      values_(aspects_.size()),
      results_((aspects_.size() + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes) {
  for (const Aspect& aspect : aspects_) {
    mixers_.emplace_back(inputs, aspect.count * detailCount(aspect.detail), initialWeight);
  }
}

void MixerLayer::beginByte() {
  for (std::size_t i = 0; i < aspects_.size(); ++i) values_[i] = aspects_[i].value();
}

std::span<const float> MixerLayer::mix(std::span<const float> inputs, const BitPosition& at) {
  if (inputs.size() >= 128) {
    for (std::size_t i = 0; i < mixers_.size(); ++i) {
      const Detail detail = aspects_[i].detail;
      mixers_[i].prefetch(values_[i] * detailCount(detail) + detailValue(detail, at));
    }
  }
  for (std::size_t i = 0; i < mixers_.size(); ++i) {
    const Detail detail = aspects_[i].detail;
    results_[i] = mixers_[i].mix(inputs, values_[i] * detailCount(detail) + detailValue(detail, at));
  }
  return results_;
}

void MixerLayer::update(std::span<const float> inputs, int bit, float learningRate, float newSetBoost,
                        MixerSlowing slowing) {
  for (Mixer& mixer : mixers_) {
    const auto trained = static_cast<float>(mixer.timesTrained());
    const float slower = slowing.late + (1.0f - slowing.late) * slowing.halfway / (slowing.halfway + trained);
    mixer.update(inputs, bit, learningRate * slower * (1.0f + newSetBoost / (1.0f + trained / kNewSetFade)));
  }
}

}  // namespace silpack
