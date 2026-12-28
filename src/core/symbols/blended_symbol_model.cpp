#include "core/symbols/blended_symbol_model.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/hash.h"
#include "core/model/logistic.h"

namespace silpack {
namespace {

constexpr float kFirstRate = 0.0015f;
constexpr float kNewSetBoost = 4.0f;    // extra rate for weights that had little training
constexpr float kNewSetFade = 1000.0f;  // bits
constexpr float kSecondRate = 0.002f;
constexpr float kLastRate = 0.0002f;
constexpr float kBias = 0.4f;
constexpr float kMinProbability = 1.0f / (1 << 22);
constexpr float kMinHintChance = 1.0f / (1 << 16);

constexpr int kRefinerBits = 16;
constexpr int kCorrectionBits = 20;
constexpr std::size_t kHintInputs = 2;

std::size_t roundUp(std::size_t n) { return (n + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes; }

float boostedRate(const Mixer& mixer, float rate) {
  return rate * (1.0f + kNewSetBoost / (1.0f + static_cast<float>(mixer.timesTrained()) / kNewSetFade));
}

}  // namespace

BlendedSymbolModel::BlendedSymbolModel(const Options& options)
    : corrections_(options.correctForecast ? std::size_t{1} << kCorrectionBits : 0),
      bits_(options.bits),
      trust_(options.contexts),
      hints_(options.hints),
      hintChances_(options.hints * Hint::kGroups * 8 * 2),
      inputs_(roundUp(options.contexts * ContextPredictor::kInputs + options.hints * kHintInputs + 1 +
                      options.forecasts * 2 + (options.correctForecast ? 2 : 0))),
      nextInputs_(inputs_.size()),
      aspectValues_(options.aspects.size()),
      results_(roundUp(options.aspects.size() + 2)),
      refiners_(kRefiners, Refiner(std::size_t{1} << kRefinerBits)),
      lastMixer_(Mixer::kLanes, 256, 1.0f / (1 + kRefiners)) {
  for (std::size_t i = 0; i < options.contexts; ++i)
    contexts_.emplace_back(false, options.tableBits, options.forecasts ? 8 : 2);
  const float firstWeight = 0.6f / static_cast<float>(options.contexts + 1);
  mixers_.emplace_back(inputs_.size(), 256, firstWeight);
  mixers_.emplace_back(inputs_.size(), (options.contexts + 1) * 8, firstWeight);
  for (const std::size_t count : options.aspects)
    mixers_.emplace_back(inputs_.size(), count * 8, firstWeight);
  const float mainWeight = 1.0f / static_cast<float>(mixers_.size());
  mainMixers_.emplace_back(results_.size(), 256, mainWeight);
  mainMixers_.emplace_back(results_.size(), options.aspects.empty() ? 8 : options.aspects[0] * 8, mainWeight);
}

void BlendedSymbolModel::begin(std::span<const std::optional<std::uint64_t>> contexts,
                               std::span<const Hint> hints, std::span<const std::size_t> aspects,
                               std::span<const std::span<const float>> forecasts,
                               std::span<const std::uint64_t> extra) {
  forecasts_ = forecasts;
  if (!corrections_.empty()) {
    clues_.clear();
    const auto add = [&](std::uint64_t clue) { clues_.push_back(hashOf({clues_.size(), clue})); };
    for (const auto aspect : aspects) add(aspect);
    for (const auto context : contexts) add(context.value_or(0));
    for (const auto clue : extra) add(clue);
    active_.resize(clues_.size());
  }
  partial_ = 1;
  bitsSeen_ = 0;
  myTeam().run(contexts_.size() * ContextPredictor::kBitTime, [&](std::size_t share, std::size_t shares) {
    const Range some = ContextPredictor::shareOfAll(contexts_.size(), share, shares);
    for (std::size_t i = some.begin; i < some.end; ++i)
      contexts_[i].setContext(contexts[i] ? std::optional(hashOf({i, *contexts[i]})) : std::nullopt);
    for (std::size_t i = some.begin; i < some.end; ++i) contexts_[i].beginByte();
    ContextPredictor::prepareInputs(contexts_, some, partial_, trust_.data(), nextInputs_.data());
  });
  known_ = 0;
  for (const ContextPredictor& context : contexts_) known_ += context.seenBefore();
  for (std::size_t i = 0; i < hints_.size(); ++i) hints_[i] = {hints[i].value, hints[i].group, nullptr};
  std::copy(aspects.begin(), aspects.end(), aspectValues_.begin());
  const std::uint64_t second = contexts_.size() > 1 ? contexts[1].value_or(0) : 0;
  refinerSituations_ = {hashOf({contexts[0].value_or(0)}), hashOf({second}),
                        aspects.empty() ? 0 : aspects[0]};
  predict();
}

Probability BlendedSymbolModel::p1() const {
  return static_cast<Probability>(static_cast<double>(p_) * 4294967296.0);
}

void BlendedSymbolModel::addHints(float* inputs) {
  for (std::size_t i = 0; i < hints_.size(); ++i, inputs += kHintInputs) {
    HintState& hint = hints_[i];
    hint.chance = nullptr;
    inputs[0] = inputs[1] = 0.0f;
    if (!hint.value) continue;
    const std::uint32_t whole = *hint.value | 1u << bits_;
    if (whole >> (bits_ - bitsSeen_) != partial_) continue;  // it has turned out wrong
    const std::size_t bit = whole >> (bits_ - bitsSeen_ - 1) & 1u;
    const auto position = static_cast<std::size_t>(bitsSeen_);
    hint.chance = &hintChances_[(((i * Hint::kGroups + hint.group) * 8 + position) * 2) + bit];
    inputs[0] = logit(hint.chance->p1());
    inputs[1] = (hint.chance->p1() - 0.5f) * 2.0f;
  }
}

// An additional forecast starts from the combined log odds of the field
// predictors. Each context can correct it separately at every bit prefix.
// For example, a new procedure often begins with the same stack adjustment.
void BlendedSymbolModel::correct(const float* forecasts, float* inputs) {
  float sum = 0.0f;
  for (std::size_t i = 0; i < forecasts_.size(); ++i) sum = 0.8f * sum + forecasts[i * 2];
  for (const Correction* item : active_) sum += item->offset;
  inputs[0] = std::clamp(sum, -12.0f, 12.0f);
  corrected_ = logistic(inputs[0]);
  inputs[1] = corrected_ * 2.0f - 1.0f;
}

void BlendedSymbolModel::predict() {
  // Look up the sparse weights ahead of time. The other forecasts can
  // proceed while the scattered reads are in flight.
  for (std::size_t i = 0; i < clues_.size(); ++i) {
    const auto slot = hashOf({clues_[i], partial_}) >> (64 - kCorrectionBits);
    active_[i] = &corrections_[slot];
    __builtin_prefetch(active_[i], 1);
  }
  std::swap(inputs_, nextInputs_);
  float* next = inputs_.data() + contexts_.size() * ContextPredictor::kInputs;
  addHints(next);
  next += hints_.size() * kHintInputs;
  *next++ = kBias;
  const float* forecastInputs = next;
  for (const auto forecast : forecasts_) {
    if (forecast.empty()) {
      next[0] = next[1] = 0;
      next += 2;
      continue;
    }
    // Restrict the forecast to the values with the right leading bits.
    const std::size_t half = std::size_t{1} << (bits_ - bitsSeen_ - 1);
    const std::size_t start = (partial_ - (std::size_t{1} << bitsSeen_)) * 2 * half;
    float zeros = 1e-7f, ones = 1e-7f;
    for (std::size_t i = start; i < start + half; ++i) {
      zeros += forecast[i];
      ones += forecast[i + half];
    }
    next[0] = naturalLog(ones / zeros);
    next[1] = (ones / (ones + zeros) - 0.5f) * 2.0f;
    next += 2;
  }

  if (!corrections_.empty()) correct(forecastInputs, next);
  const auto position = static_cast<std::size_t>(bitsSeen_);
  const auto setOf = [&](std::size_t mixer) -> std::size_t {
    if (mixer == 0) return partial_;
    return (mixer == 1 ? known_ : aspectValues_[mixer - 2]) * 8 + position;
  };
  myTeam().run(mixTime(), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(mixers_.size(), share, shares);
    for (std::size_t i = some.begin; i < some.end; ++i) results_[i] = mixers_[i].mix(inputs_, setOf(i));
  });
  const float blend =
      0.5f *
      (mainMixers_[0].mix(results_, partial_) +
       mainMixers_[1].mix(results_, aspectValues_.empty() ? position : aspectValues_[0] * 8 + position));

  opinions_[0] = blend;
  for (std::size_t i = 0; i < kRefiners; ++i) {
    const std::size_t slot = hashOf({refinerSituations_[i], partial_}) >> (64 - kRefinerBits);
    const float refined = refiners_[i].refine(blend, slot);
    opinions_[i + 1] = logit(std::clamp(refined, kMinProbability, 1.0f - kMinProbability));
  }
  p_ = std::clamp(logistic(lastMixer_.mix(opinions_, partial_)), kMinProbability, 1.0f - kMinProbability);
}

std::size_t BlendedSymbolModel::mixTime() const { return mixers_.size() * inputs_.size() / 40; }

void BlendedSymbolModel::update(int bit) {
  partial_ = partial_ << 1 | static_cast<std::uint32_t>(bit);
  const bool ends = ++bitsSeen_ == bits_;
  // ContextPredictor expects whole bytes: the symbol makes up the top bits.
  const auto byte = static_cast<std::uint8_t>(partial_ << (8 - bits_));
  const std::size_t time = contexts_.size() * ContextPredictor::kBitTime + 2 * mixTime();
  myTeam().run(time, [&](std::size_t share, std::size_t shares) {
    // With extra forecasts, the mixers settle on smaller updates after enough training.
    const Range some = shareOf(mixers_.size(), share, shares);
    for (std::size_t i = some.begin; i < some.end; ++i) {
      float rate = boostedRate(mixers_[i], kFirstRate);
      if (!forecasts_.empty())
        rate *= 0.2f + 0.8f / (1.0f + static_cast<float>(mixers_[i].timesTrained()) / 12000.0f);
      mixers_[i].update(inputs_, bit, rate);
    }
    const Range contexts = ContextPredictor::shareOfAll(contexts_.size(), share, shares);
    for (std::size_t i = contexts.begin; i < contexts.end; ++i) contexts_[i].update(bit);
    if (ends) {
      for (std::size_t i = contexts.begin; i < contexts.end; ++i) contexts_[i].endByte(byte);
    } else {
      ContextPredictor::prepareInputs(contexts_, contexts, partial_, trust_.data(), nextInputs_.data());
    }
    if (share == 0) updateOthers(bit);
  });
  if (!ends) predict();
}

/// All but the contexts and their mixers.
void BlendedSymbolModel::updateOthers(int bit) {
  if (!corrections_.empty()) {
    const float error = static_cast<float>(bit) - corrected_;
    for (auto* value : active_) {
      value->squares = std::min(120.0f, value->squares + error * error);
      value->offset += 0.45f * error / std::sqrt(1.0f + value->squares);
    }
  }
  for (Mixer& mixer : mainMixers_) mixer.update(results_, bit, kSecondRate);
  for (Refiner& refiner : refiners_) refiner.update(bit);
  lastMixer_.update(opinions_, bit, kLastRate);
  for (HintState& hint : hints_) {
    if (hint.chance) hint.chance->update(bit, kMinHintChance);
  }
}

}  // namespace silpack
