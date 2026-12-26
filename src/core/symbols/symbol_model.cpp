#include "core/symbols/symbol_model.h"

#include <algorithm>
#include <array>

#include "core/hash.h"
#include "core/model/logistic.h"

namespace silpack {
namespace {

constexpr float kInitialWeight = 0.2f;
constexpr float kNewSetBoost = 6.0f;   // extra rate for weights that had little training
constexpr float kNewSetFade = 300.0f;  // bits
constexpr float kLastRate = 0.002f;
constexpr float kBias = 0.4f;
constexpr float kRefinedShare = 0.4f;
constexpr float kMinProbability = 1.0f / (1 << 20);

constexpr std::array<std::size_t, 2> kGuideValues = {64, 256};

std::size_t roundUp(std::size_t n) { return (n + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes; }

}  // namespace

SymbolModel::SymbolModel(const Options& options)
    : bits_(options.bits),
      trust_(options.contexts),
      inputs_(roundUp(options.contexts * ContextPredictor::kInputs + 1)),
      results_(Mixer::kLanes),
      lastMixer_(Mixer::kLanes, 256, 1.0f / static_cast<float>(2 + options.guides)),
      refiner_(kGuideValues[0] * 256),
      learningRate_(options.learningRate),
      guides_(options.guides) {
  for (std::size_t i = 0; i < options.contexts; ++i) contexts_.emplace_back(false, options.tableBits);
  mixers_.emplace_back(inputs_.size(), 256, kInitialWeight);
  mixers_.emplace_back(inputs_.size(), (options.contexts + 1) * 8, kInitialWeight);
  for (std::size_t i = 0; i < guides_.size(); ++i) {
    mixers_.emplace_back(inputs_.size(), kGuideValues[i] * 8, kInitialWeight);
  }
}

void SymbolModel::begin(std::span<const std::uint64_t> contexts) {
  known_ = 0;
  for (std::size_t i = 0; i < contexts_.size(); ++i) {
    contexts_[i].setContext(hashOf({i, contexts[i]}));
    contexts_[i].beginByte();
    known_ += contexts_[i].seenBefore();
  }
  for (std::size_t i = 0; i < guides_.size(); ++i) guides_[i] = hashOf({contexts[i]}) % kGuideValues[i];
  partial_ = 1;
  bitsSeen_ = 0;
  predict();
}

Probability SymbolModel::p1() const {
  return static_cast<Probability>(static_cast<double>(p_) * 4294967296.0);
}

void SymbolModel::predict() {
  float* next = inputs_.data();
  for (std::size_t i = 0; i < contexts_.size(); ++i) {
    trust_[i] = contexts_[i].predict(partial_, next);
    next += ContextPredictor::kInputs;
  }
  toLogits(std::span(inputs_).first(trust_.size() * ContextPredictor::kInputs));
  for (std::size_t i = 0; i < trust_.size(); ++i) inputs_[i * ContextPredictor::kInputs] *= trust_[i];
  *next = kBias;

  const auto position = static_cast<std::size_t>(bitsSeen_);
  results_[0] = mixers_[0].mix(inputs_, partial_);
  results_[1] = mixers_[1].mix(inputs_, known_ * 8 + position);
  for (std::size_t i = 0; i < guides_.size(); ++i) {
    results_[2 + i] = mixers_[2 + i].mix(inputs_, guides_[i] * 8 + position);
  }
  blend_ = lastMixer_.mix(results_, partial_);
  const float refined = refiner_.refine(blend_, guides_[0] * 256 + partial_);
  p_ = std::clamp(logistic(blend_) * (1.0f - kRefinedShare) + refined * kRefinedShare, kMinProbability,
                  1.0f - kMinProbability);
}

void SymbolModel::update(int bit) {
  for (Mixer& mixer : mixers_) {
    const auto trained = static_cast<float>(mixer.timesTrained());
    mixer.update(inputs_, bit, learningRate_ * (1.0f + kNewSetBoost / (1.0f + trained / kNewSetFade)));
  }
  lastMixer_.update(results_, bit, kLastRate);
  refiner_.update(bit);
  for (ContextPredictor& context : contexts_) context.update(bit);

  partial_ = partial_ << 1 | static_cast<std::uint32_t>(bit);
  if (++bitsSeen_ < bits_) {
    predict();
  } else {
    end();
  }
}

void SymbolModel::end() {
  // ContextPredictor expects whole bytes: the symbol makes up the top bits.
  const auto byte = static_cast<std::uint8_t>(partial_ << (8 - bits_));
  for (ContextPredictor& context : contexts_) context.endByte(byte);
}

}  // namespace silpack
