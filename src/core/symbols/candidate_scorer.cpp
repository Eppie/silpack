#include "core/symbols/candidate_scorer.h"

#include <algorithm>
#include <array>

#include "core/hash.h"
#include "core/model/logistic.h"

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

}  // namespace

CandidateScorer::CandidateScorer(const Options& options)
    : options_(options),
      table_(options.features << options.tableBits),
      missChances_(options.features * options.situations),
      reliability_(options.features * kMaxBits * kTrustLevels * kLevels),
      missWeights_(options.features),
      used_(options.features) {
  for (std::size_t i = 0; i < reliability_.size(); ++i) {
    reliability_[i] = LearnedChance(logistic((static_cast<float>(i % kLevels) - kCenter + 0.5f) * 0.5f));
  }
}

void CandidateScorer::describe(std::span<const std::uint32_t> candidates,
                               std::span<const std::uint64_t> features, int bits, std::size_t situation) {
  candidates_.assign(candidates.begin(), candidates.end());
  features_.assign(features.begin(), features.end());
  situation_ = situation;
  bits_ = bits;
  bitsLeft_ = 0;
}

void CandidateScorer::begin(std::uint64_t key) {
  scores_.resize(features_.size());
  weights_.resize(features_.size());
  for (std::size_t i = 0; i < features_.size(); ++i) {
    const std::size_t feature = i % options_.features;
    scores_[i] = &find(feature, hashOf({features_[i], key, feature}));
    weights_[i] = static_cast<float>(scores_[i]->chance) + kMinWeight;
  }
  for (std::size_t i = 0; i < options_.features; ++i) {
    missWeights_[i] = missChances_[i * options_.situations + situation_].p1() * kScale + 1.0f;
  }
  soFar_ = 0;
  bitsLeft_ = bits_;
}

CandidateScorer::Score& CandidateScorer::find(std::size_t feature, std::uint64_t hash) {
  const auto owner = static_cast<std::uint16_t>(hash | 1);
  const std::size_t index = (feature << options_.tableBits) + (hash >> (64 - options_.tableBits));
  Score& first = table_[index];
  Score& second = table_[index ^ 1];
  if (first.owner == owner) return first;
  if (second.owner == owner) return second;
  Score& victim = first.count <= second.count ? first : second;
  victim = {owner, static_cast<std::uint16_t>(options_.firstChance * kScale), 0};
  return victim;
}

bool CandidateScorer::agrees(std::uint32_t candidate) const {
  return bitsLeft_ == bits_ || (candidate >> bitsLeft_ & ((1u << (bits_ - bitsLeft_)) - 1)) == soFar_;
}

void CandidateScorer::predict(float* inputs) {
  const std::size_t features = options_.features;
  if (!isActive()) {
    std::fill_n(inputs, 2 * features, 0.0f);
    return;
  }
  std::array<float, kMaxFeatures> zeros{};
  std::array<float, kMaxFeatures> ones{};
  for (std::size_t j = 0; j < candidates_.size(); ++j) {
    if (!agrees(candidates_[j])) continue;
    auto& sums = candidates_[j] >> (bitsLeft_ - 1) & 1 ? ones : zeros;
    for (std::size_t i = 0; i < features; ++i) sums[i] += weights_[j * features + i];
  }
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
    used_[i] =
        &reliability_[((i * kMaxBits + static_cast<std::size_t>(bitsLeft_ - 1)) * kTrustLevels + trust) *
                          kLevels +
                      level];
    inputs[2 * i] = odds;
    inputs[2 * i + 1] = logit(used_[i]->p1());
  }
}

void CandidateScorer::update(int bit) {
  if (!isActive()) return;
  for (LearnedChance* chance : used_) chance->update(bit, 1.0f / 4096);
  soFar_ = soFar_ << 1 | static_cast<std::uint32_t>(bit);
  if (--bitsLeft_ == 0) learn();
}

void CandidateScorer::learn() {
  const std::uint32_t mask = bits_ == 32 ? ~0u : (1u << bits_) - 1;
  bool missed = true;
  for (std::size_t j = 0; j < candidates_.size(); ++j) {
    const bool isRight = (candidates_[j] & mask) == soFar_;
    if (isRight) missed = false;
    for (std::size_t i = 0; i < options_.features; ++i) {
      Score& score = *scores_[j * options_.features + i];
      const auto chance = static_cast<float>(score.chance);
      const float target = isRight ? kScale : 0.0f;
      score.chance = static_cast<std::uint16_t>(chance + (target - chance) /
                                                             (static_cast<float>(score.count) + kRateOffset));
      if (score.count < kCountLimit) ++score.count;
    }
  }
  for (std::size_t i = 0; i < options_.features; ++i) {
    missChances_[i * options_.situations + situation_].update(missed);
  }
}

}  // namespace silpack
