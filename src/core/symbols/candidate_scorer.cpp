#include "core/symbols/candidate_scorer.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/hash.h"
#include "core/model/activation.h"
#include "core/model/stretch_squash.h"
#include "core/team.h"

namespace silpack {
namespace {

constexpr float kScale = 65535.0f;
constexpr float kMinWeight = 8.0f;
constexpr float kRateOffset = 1.6f;  // the nth update moves a chance by 1 / (n + offset)
constexpr std::uint8_t kCountLimit = 250;

constexpr std::size_t kLevels = 24;
constexpr float kCenter = 12.0f;
constexpr std::size_t kTrustLevels = 3;
constexpr std::size_t kMaxBits = 32;

constexpr int kWeightBits = 17;  // room for the weights of each feature
constexpr float kMinError = 0.0001f;

// Different threads do different features, in groups that keep them off each other's cache lines.
constexpr std::size_t kGroup = 4;
// Roughly how many nanoseconds one feature of one candidate takes.
constexpr std::size_t kLookUpTime = 5;
constexpr std::size_t kLearnTime = 5;

}  // namespace

CandidateScorer::CandidateScorer(const Options& options)
    : options_(options),
      coefficients_(makeZeroed<Weight>(options.features << kWeightBits)),
      table_(options.features << options.tableBits),
      missProbabilities_(options.features * options.situations),
      reliability_(options.features * kMaxBits * kTrustLevels * kLevels),
      missWeights_(options.features),
      usedReliability_(options.features) {
  for (std::size_t i = 0; i < reliability_.size(); ++i) {
    reliability_[i] =
        AdaptiveBitProbability(squash((static_cast<float>(i % kLevels) - kCenter + 0.5f) * 0.5f));
  }
}

std::size_t CandidateScorer::groups() const { return (options_.features + kGroup - 1) / kGroup; }

void CandidateScorer::describe(std::span<const std::uint32_t> candidates,
                               std::span<const std::uint64_t> features, int bits, std::size_t situation) {
  candidates_.assign(candidates.begin(), candidates.end());
  features_.assign(features.begin(), features.end());
  hashes_.resize(features_.size());
  situation_ = situation;
  bits_ = bits;
  bitsLeft_ = 0;
}

void CandidateScorer::begin(std::uint64_t key) {
  const std::size_t count = candidates_.size(), features = options_.features;
  scores_.resize(features_.size());
  weights_.resize(features_.size());
  used_.resize(features_.size());
  sums_.assign(groups() * count, 0.0f);
  myTeam().run(features_.size() * kLookUpTime, [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(features, share, shares, kGroup);
    // Ask for all the memory first, so that it can arrive at the same time.
    for (std::size_t j = 0; j < count; ++j) {
      for (std::size_t i = some.begin; i < some.end; ++i) {
        const std::size_t at = j * features + i;
        const std::uint64_t hash = hashes_[at] = hashOf({features_[at], key, i});
        used_[at] = &coefficients_[(i << kWeightBits) + (hash & ((1u << kWeightBits) - 1))];
        __builtin_prefetch(&table_[placeOf(i, hash)], 1);
        __builtin_prefetch(used_[at], 1);
      }
    }
    for (std::size_t j = 0; j < count; ++j) {
      for (std::size_t i = some.begin; i < some.end; ++i) {
        const std::size_t at = j * features + i;
        scores_[at] = &find(i, hashes_[at]);
        weights_[at] = static_cast<float>(scores_[at]->scaledProbability) + kMinWeight;
        sums_[i / kGroup * count + j] += used_[at]->value;
      }
    }
  });
  probabilities_.assign(count, 0.0f);
  for (std::size_t group = 0; group < groups(); ++group) {
    for (std::size_t j = 0; j < count; ++j) probabilities_[j] += sums_[group * count + j];
  }
  softmaxInPlace(probabilities_, 30.0f);
  for (std::size_t i = 0; i < features; ++i) {
    missWeights_[i] = missProbabilities_[i * options_.situations + situation_].p1() * kScale + 1.0f;
  }
  soFar_ = 0;
  bitsLeft_ = bits_;
}

std::size_t CandidateScorer::placeOf(std::size_t feature, std::uint64_t hash) const {
  return (feature << options_.tableBits) + (hash >> (64 - options_.tableBits));
}

CandidateScorer::Score& CandidateScorer::find(std::size_t feature, std::uint64_t hash) {
  const auto owner = static_cast<std::uint16_t>(hash | 1);
  const std::size_t index = placeOf(feature, hash);
  Score& first = table_[index];
  Score& second = table_[index ^ 1];
  if (first.owner == owner) return first;
  if (second.owner == owner) return second;
  Score& victim = first.count <= second.count ? first : second;
  victim = {owner, static_cast<std::uint16_t>(options_.initialProbability * kScale), 0};
  return victim;
}

bool CandidateScorer::agrees(std::uint32_t candidate) const {
  return bitsLeft_ == bits_ || (candidate >> bitsLeft_ & ((1u << (bits_ - bitsLeft_)) - 1)) == soFar_;
}

void CandidateScorer::predict(float* inputs) {
  const std::size_t features = options_.features;
  if (!isActive()) {
    std::fill_n(inputs, this->inputs(), 0.0f);
    return;
  }
  std::array<float, 2> joint = {1e-6f, 1e-6f};
  std::array<float, kMaxFeatures> zeros{};
  std::array<float, kMaxFeatures> ones{};
  for (std::size_t j = 0; j < candidates_.size(); ++j) {
    if (!agrees(candidates_[j])) continue;
    const std::uint32_t bit = candidates_[j] >> (bitsLeft_ - 1) & 1;
    joint[bit] += probabilities_[j];
    auto& sums = bit ? ones : zeros;
    for (std::size_t i = 0; i < features; ++i) sums[i] += weights_[j * features + i];
  }
  inputs[2 * features] = naturalLog(joint[1] / joint[0]);
  inputs[2 * features + 1] = (joint[1] - joint[0]) / (joint[1] + joint[0]);
  // A number that is not among the candidates can be anything. Fewer of those agree with every
  // further bit.
  const int bitsSeen = bits_ - bitsLeft_;
  const float missShare = 0.5f / static_cast<float>(1u << std::min(12, 2 * bitsSeen));
  for (std::size_t i = 0; i < features; ++i) {
    const float miss = missWeights_[i] * missShare;
    const float odds = naturalLog((ones[i] + miss) / (zeros[i] + miss));
    const float total = ones[i] + zeros[i];
    const std::size_t trust = total > missWeights_[i] * 4 ? 2 : total > missWeights_[i] / 4 ? 1 : 0;
    const auto level =
        static_cast<std::size_t>(std::clamp(odds * 2 + kCenter, 0.0f, static_cast<float>(kLevels) - 1.0f));
    usedReliability_[i] =
        &reliability_[((i * kMaxBits + static_cast<std::size_t>(bitsLeft_ - 1)) * kTrustLevels + trust) *
                          kLevels +
                      level];
    inputs[2 * i] = odds;
    inputs[2 * i + 1] = stretch(usedReliability_[i]->p1());
  }
}

void CandidateScorer::update(int bit) {
  if (!isActive()) return;
  for (AdaptiveBitProbability* estimate : usedReliability_) estimate->update(bit, 1.0f / 4096);
  soFar_ = soFar_ << 1 | static_cast<std::uint32_t>(bit);
  if (--bitsLeft_ == 0) learn();
}

void CandidateScorer::learn() {
  const std::uint32_t mask = bits_ == 32 ? ~0u : (1u << bits_) - 1;
  const std::size_t count = candidates_.size(), features = options_.features;
  const auto isRight = [&](std::size_t j) { return (candidates_[j] & mask) == soFar_; };
  float right = 0;
  bool missed = true;
  for (std::size_t j = 0; j < count; ++j) {
    if (!isRight(j)) continue;
    right += probabilities_[j];
    missed = false;
  }
  // Several addresses can share the same low byte. Split its credit between them.
  errors_.assign(count, 0.0f);
  for (std::size_t j = 0; j < count && right > 0; ++j) {
    errors_[j] = (isRight(j) ? probabilities_[j] / right : 0.0f) - probabilities_[j];
  }
  myTeam().run(features_.size() * kLearnTime, [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(features, share, shares, kGroup);
    for (std::size_t j = 0; j < count; ++j) {
      const float error = errors_[j];
      const float target = isRight(j) ? kScale : 0.0f;
      for (std::size_t i = some.begin; i < some.end; ++i) {
        const std::size_t at = j * features + i;
        if (std::abs(error) > kMinError) {
          Weight& weight = *used_[at];
          weight.squares = std::min(100.0f, weight.squares + error * error);
          weight.value += 0.125f * error / std::sqrt(0.5f + weight.squares);
        }
        Score& score = *scores_[at];
        const auto scaledProbability = static_cast<float>(score.scaledProbability);
        score.scaledProbability = static_cast<std::uint16_t>(
            scaledProbability +
            (target - scaledProbability) / (static_cast<float>(score.count) + kRateOffset));
        if (score.count < kCountLimit) ++score.count;
      }
    }
  });
  for (std::size_t i = 0; i < features; ++i) {
    missProbabilities_[i * options_.situations + situation_].update(missed);
  }
}

}  // namespace silpack
