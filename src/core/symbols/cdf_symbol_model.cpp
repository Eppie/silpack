#include "core/symbols/cdf_symbol_model.h"

#include <algorithm>

#include "core/hash.h"
#include "core/model/stretch_squash.h"

namespace silpack {
namespace {

constexpr float kContextWeight = 0.05f;
constexpr float kRate = 0.002f;
constexpr float kNewSetBoost = 6.0f;   // extra rate for weights that had little training
constexpr float kNewSetFade = 300.0f;  // bits
constexpr float kLastRate = 0.001f;
constexpr float kBias = 0.4f;
constexpr float kApmWeight = 0.3f;
constexpr float kMinShare = 1e-7f;  // of a distribution. Less than this says nothing
constexpr float kMinProbability = 1.0f / (1 << 20);

std::size_t roundUp(std::size_t n) { return (n + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes; }

}  // namespace

CdfSymbolModel::CdfSymbolModel(const Options& options)
    : options_(options),
      guides_(options.distributions),
      contexts_(options.contexts),
      inputs_(roundUp(options.contexts * ContextPredictor::kInputs + options.distributions + 1)),
      results_(Mixer::kLanes),
      lastMixer_(Mixer::kLanes, static_cast<std::size_t>(options.bits), 1.0f / 3),
      apm_(static_cast<std::size_t>(options.bits) * options.sets1) {
  for (std::size_t i = 0; i < options.contexts; ++i) predictors_.emplace_back(false, options.tableBits);

  // To begin with, trust the distributions.
  Array<float> start(inputs_.size());
  const std::size_t fromContexts = options.contexts * ContextPredictor::kInputs;
  std::fill_n(start.begin(), fromContexts, kContextWeight);
  std::fill_n(start.begin() + static_cast<std::ptrdiff_t>(fromContexts), options.distributions,
              1.0f / static_cast<float>(options.distributions));
  const auto bits = static_cast<std::size_t>(options.bits);
  mixers_.emplace_back(start, bits);
  mixers_.emplace_back(start, bits * options.sets1);
  mixers_.emplace_back(start, bits * options.sets2);
}

void CdfSymbolModel::begin(std::initializer_list<const DiscreteDistribution*> distributions,
                           std::initializer_list<std::uint64_t> contexts, std::size_t set1,
                           std::size_t set2) {
  auto guide = guides_.begin();
  for (const DiscreteDistribution* distribution : distributions) *guide++ = {.distribution = distribution};
  std::copy(contexts.begin(), contexts.end(), contexts_.begin());
  set1_ = set1;
  set2_ = set2;
  partial_ = 1;
  bitsSeen_ = 0;
  beginByte();
  predict();
}

void CdfSymbolModel::beginByte() {
  partialByte_ = 1;
  for (std::size_t i = 0; i < predictors_.size(); ++i) {
    predictors_[i].setContext(hashOf({i, contexts_[i], partial_}));
    predictors_[i].beginByte();
  }
}

BitProbability32 CdfSymbolModel::p1() const {
  return static_cast<BitProbability32>(static_cast<double>(p_) * 4294967296.0);
}

void CdfSymbolModel::predict() {
  float* next = inputs_.data();
  for (ContextPredictor& predictor : predictors_) {
    const float trust = predictor.predict(partialByte_, next);
    stretchInPlace(std::span(next, ContextPredictor::kInputs));
    next[0] *= trust;
    next += ContextPredictor::kInputs;
  }
  // The number is from `low` up to but not including `low + size`.
  const int left = options_.bits - bitsSeen_;
  const auto size = std::int32_t{1} << left;
  const auto low = static_cast<std::int32_t>((partial_ << left) - (1u << options_.bits));
  for (Guide& guide : guides_) {
    guide.belowMiddle = guide.distribution->probabilityBelow(low + size / 2);
    const float lower = guide.belowMiddle - guide.belowLow + kMinShare;
    const float upper = guide.belowHigh - guide.belowMiddle + kMinShare;
    *next++ = std::clamp(naturalLog(upper / lower), -kMaxLogOdds, kMaxLogOdds);
  }
  *next = kBias;

  const auto position = static_cast<std::size_t>(bitsSeen_);
  const auto bits = static_cast<std::size_t>(options_.bits);
  results_[0] = mixers_[0].mix(inputs_, position);
  results_[1] = mixers_[1].mix(inputs_, set1_ * bits + position);
  results_[2] = mixers_[2].mix(inputs_, set2_ * bits + position);
  const float blend = lastMixer_.mix(results_, position);
  const float mappedProbability = apm_.predict(blend, set1_ * bits + position);
  p_ = std::clamp(lastMixer_.probability() * (1.0f - kApmWeight) + mappedProbability * kApmWeight,
                  kMinProbability, 1.0f - kMinProbability);
}

void CdfSymbolModel::update(int bit) {
  for (Mixer& mixer : mixers_) {
    const auto trained = static_cast<float>(mixer.timesTrained());
    mixer.update(inputs_, bit, kRate * (1.0f + kNewSetBoost / (1.0f + trained / kNewSetFade)));
  }
  lastMixer_.update(results_, bit, kLastRate);
  apm_.update(bit);
  for (ContextPredictor& predictor : predictors_) predictor.update(bit);
  for (Guide& guide : guides_) (bit ? guide.belowLow : guide.belowHigh) = guide.belowMiddle;

  partial_ = partial_ << 1 | static_cast<std::uint32_t>(bit);
  partialByte_ = partialByte_ << 1 | static_cast<std::uint32_t>(bit);
  ++bitsSeen_;
  const bool isComplete = bitsSeen_ == options_.bits;
  if (isComplete || bitsSeen_ % 8 == 0) {
    // ContextPredictor expects whole bytes: these bits make up the top of one.
    const auto byte = static_cast<std::uint8_t>(partialByte_ << (7 - (bitsSeen_ - 1) % 8));
    for (ContextPredictor& predictor : predictors_) predictor.endByte(byte);
    if (!isComplete) beginByte();
  }
  if (!isComplete) predict();
}

}  // namespace silpack
