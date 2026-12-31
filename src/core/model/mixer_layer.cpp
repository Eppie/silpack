#include "core/model/mixer_layer.h"

#include <algorithm>
#include <utility>

namespace silpack {
namespace {

using Detail = MixerContext::Detail;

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

MixerLayer::MixerLayer(std::vector<MixerContext> mixerContexts, std::size_t inputs, float initialWeight)
    : mixerContexts_(std::move(mixerContexts)),
      values_(mixerContexts_.size()),
      results_((mixerContexts_.size() + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes) {
  for (const MixerContext& mixerContext : mixerContexts_) {
    mixers_.emplace_back(inputs, mixerContext.count * detailCount(mixerContext.detail), initialWeight);
  }
}

void MixerLayer::share(std::span<MixerLayer*> layers) {
  if (layers.size() < 2) return;
  auto& first = *layers.front();
  first.peers_.assign(layers.begin(), layers.end());
  first.previousCounts_.clear();
  for (const auto& mixer : first.mixers_) first.previousCounts_.push_back(mixer.timesTrained_);
}

void MixerLayer::publish(std::size_t worker, std::size_t workers) {
  if (peers_.empty() || mixers_.empty()) return;
  std::vector<float> mean(mixers_.front().inputs_);
  for (std::size_t i = 0; i < mixers_.size(); ++i) {
    // Each worker owns a disjoint range of sets. Average only layers that have
    // trained that set since the last block: most words occur in just one section.
    auto& before = previousCounts_[i];
    const std::size_t n = mixers_[i].inputs_;
    const std::size_t end = before.size() * (worker + 1) / workers;
    for (std::size_t set = before.size() * worker / workers; set < end; ++set) {
      std::size_t count = 0;
      std::uint32_t most = before[set];
      for (auto* peer : peers_) {
        auto& m = peer->mixers_[i];
        if (m.timesTrained_[set] == before[set]) continue;
        most = std::max(most, m.timesTrained_[set]);
        const float* weights = &m.weights_[set * n];
        if (++count == 1) {
          std::copy_n(weights, n, mean.data());
        } else {
          for (std::size_t j = 0; j < n; ++j) mean[j] += weights[j];
        }
      }
      if (!count) continue;
      if (count > 1) {
        const float scale = 1.0f / static_cast<float>(count);
        for (float& value : mean) value *= scale;
      }
      for (auto* peer : peers_) {
        auto& m = peer->mixers_[i];
        std::copy_n(mean.data(), n, &m.weights_[set * n]);
        m.isReady_[set] = 1;
        m.timesTrained_[set] = most;
      }
      before[set] = most;
    }
  }
}

void MixerLayer::beginByte() {
  for (std::size_t i = 0; i < mixerContexts_.size(); ++i) values_[i] = mixerContexts_[i].value();
}

std::size_t MixerLayer::setOf(std::size_t mixer, const BitPosition& at) const {
  const auto detail = mixerContexts_[mixer].detail;
  return values_[mixer] * detailCount(detail) + detailValue(detail, at);
}

void MixerLayer::mix(std::span<const float> inputs, const BitPosition& at, Range some) {
  for (std::size_t i = some.begin; i < some.end; ++i) results_[i] = mixers_[i].mix(inputs, setOf(i, at));
}

void MixerLayer::update(std::span<const float> inputs, int bit, float learningRate, float newSetBoost,
                        MixerTraining training, Range some) {
  for (Mixer& mixer : std::span(mixers_).subspan(some.begin, some.end - some.begin)) {
    const auto trained = static_cast<float>(mixer.timesTrained());
    const float slower = training.late + (1.0f - training.late) * training.halfway / (training.halfway + trained);
    const float rate = learningRate * slower * (1.0f + newSetBoost / (1.0f + trained / kNewSetFade));
    mixer.update(inputs, bit, rate, training.feedbackFraction, training.combined);
  }
}

}  // namespace silpack
