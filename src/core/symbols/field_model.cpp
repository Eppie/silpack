#include "core/symbols/field_model.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/hash.h"
#include "core/model/logistic.h"

namespace silpack {
namespace {

constexpr float kFirstWeightSum = 0.6f;  // of all contexts together
constexpr float kRate = 0.0015f;
constexpr float kNewSetBoost = 6.0f;   // extra rate for weights that had little training
constexpr float kNewSetFade = 500.0f;  // bits
constexpr float kSecondRate = 0.002f;
constexpr float kLastRate = 0.0002f;
constexpr float kBias = 0.4f;
constexpr float kMinGuessChance = 1e-5f;
constexpr float kMinRefined = 1e-6f;
constexpr float kMinForecast = 1e-7f;
constexpr float kMinProbability = 1.0f / (1 << 20);

constexpr int kRefinerBits = 16;
constexpr std::size_t kGuessInputs = 2;
constexpr std::size_t kForecastInputs = 2;
constexpr std::size_t kCorrectionInputs = 4;
constexpr int kCorrectionBits = 22;
constexpr std::size_t kGuessPatterns = 32;  // which of the first five guesses there are

std::size_t roundUp(std::size_t n) { return (n + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes; }

}  // namespace

FieldModel::FieldModel(Options options)
    : options_(std::move(options)),
      refiners_(kRefiners, Refiner(std::size_t{1} << kRefinerBits)),
      opinions_(Mixer::kLanes),
      lastMixer_(Mixer::kLanes, 256, 1.0f / (1 + kRefiners)) {}

void FieldModel::allocate(const Situation& situation) {
  const std::size_t contexts = situation.contexts.size();
  const std::size_t guesses = situation.guesses.size();
  for (std::size_t i = 0; i < contexts; ++i) contexts_.emplace_back(false, options_.tableBits);
  guessChances_.resize(guesses * Guess::kSituations * 8 * 2);
  guesses_.resize(guesses);
  usedGuesses_.resize(guesses);
  trust_.resize(contexts);

  constexpr std::size_t kBiasInputs = 1;
  const std::size_t fromCandidates = options_.scorer ? options_.scorer->inputs() : 0;
  inputs_.resize(roundUp(contexts * ContextPredictor::kInputs + guesses * kGuessInputs + fromCandidates +
                         (options_.usesForecast ? kForecastInputs : 0) +
                         (options_.correctForecast ? kCorrectionInputs : 0) + kBiasInputs));

  // Two more sets: how many of the contexts have occurred before, and which guesses there are.
  options_.sets.push_back(contexts + 1);
  options_.sets.push_back(kGuessPatterns);
  sets_.resize(options_.sets.size());
  results_.resize(roundUp(sets_.size()));
  const float firstWeight = kFirstWeightSum / static_cast<float>(std::max<std::size_t>(contexts, 4));
  for (const std::size_t count : options_.sets)
    mixers_.emplace_back(inputs_.size(), count << options_.bits, firstWeight);
  const float secondWeight = 1.0f / static_cast<float>(sets_.size());
  secondMixers_.emplace_back(results_.size(), 256, secondWeight);
  secondMixers_.emplace_back(results_.size(), options_.sets[0] * 8, secondWeight);
}

void FieldModel::begin(const Situation& situation, std::span<const float> forecast) {
  forecast_ = forecast;
  if (mixers_.empty()) allocate(situation);

  const std::uint64_t* const contexts = situation.contexts.begin();
  for (std::size_t i = 0; i < contexts_.size(); ++i) contexts_[i].setContext(hashOf({i, contexts[i]}));
  std::size_t known = 0;
  for (ContextPredictor& context : contexts_) {
    context.beginByte();
    known += context.seenBefore();
  }
  if (options_.correctForecast) {
    if (corrections_.empty()) corrections_.resize(1u << kCorrectionBits);
    clues_.clear();
    for (auto set : situation.sets) clues_.push_back(hashOf({clues_.size(), set}));
    for (auto key : situation.contexts) clues_.push_back(hashOf({clues_.size(), key}));
    active_.resize(clues_.size());
    if (!forecast_.empty()) values_.begin(clues_, forecast_);
  }
  mainContexts_ = {contexts[0], contexts[1]};

  std::size_t pattern = 0;
  for (std::size_t i = 0; i < guesses_.size(); ++i) {
    guesses_[i] = situation.guesses.begin()[i];
    if (guesses_[i].value >= 0) pattern |= std::size_t{1} << std::min<std::size_t>(i, 4);
  }

  std::copy(situation.sets.begin(), situation.sets.end(), sets_.begin());
  sets_[sets_.size() - 2] = known;
  sets_[sets_.size() - 1] = pattern;

  partial_ = 1;
  bitsSeen_ = 0;
  predict();
}

Probability FieldModel::p1() const {
  return static_cast<Probability>(static_cast<double>(p_) * 4294967296.0);
}

void FieldModel::predict() {
  float* next = inputs_.data();
  for (std::size_t i = 0; i < contexts_.size(); ++i) {
    trust_[i] = contexts_[i].predict(partial_, next);
    next += ContextPredictor::kInputs;
  }
  toLogits(std::span(inputs_).first(contexts_.size() * ContextPredictor::kInputs));
  for (std::size_t i = 0; i < contexts_.size(); ++i) inputs_[i * ContextPredictor::kInputs] *= trust_[i];

  const int bitsLeft = options_.bits - bitsSeen_;
  for (std::size_t i = 0; i < guesses_.size(); ++i, next += kGuessInputs) {
    usedGuesses_[i] = nullptr;
    next[0] = next[1] = 0.0f;
    if (guesses_[i].value < 0) continue;
    const std::uint32_t value = static_cast<std::uint32_t>(guesses_[i].value) | 1u << options_.bits;
    if (value >> bitsLeft != partial_) continue;
    const std::size_t bit = value >> (bitsLeft - 1) & 1;
    usedGuesses_[i] = &guessChances_[((i * Guess::kSituations + guesses_[i].situation) * 8 +
                                      static_cast<std::size_t>(bitsSeen_)) *
                                         2 +
                                     bit];
    next[0] = logit(usedGuesses_[i]->p1());
    next[1] = (usedGuesses_[i]->p1() - 0.5f) * 2.0f;
  }

  if (CandidateScorer* const scorer = options_.scorer) {
    if (!scorer->isActive() && scorer->bits() == bitsLeft &&
        (!options_.usesCandidates || options_.usesCandidates(partial_))) {
      scorer->begin(partial_);
    }
    scorer->predict(next);
    next += scorer->inputs();
  }
  if (options_.usesForecast) {
    readForecast(next);
    if (options_.correctForecast) {
      correctForecast(next);
      if (!forecast_.empty())
        values_.predict(next + kForecastInputs + 2, partial_, bitsLeft);
      else
        next[kForecastInputs + 2] = next[kForecastInputs + 3] = 0;
      next += kCorrectionInputs;
    }
    next += kForecastInputs;
  }
  *next = kBias;

  for (std::size_t i = 0; i < mixers_.size(); ++i) results_[i] = mixers_[i].mix(inputs_, bitSlot(sets_[i]));
  const auto position = static_cast<std::size_t>(bitsSeen_);
  const float blend =
      (secondMixers_[0].mix(results_, partial_) + secondMixers_[1].mix(results_, sets_[0] * 8 + position)) *
      0.5f;

  const std::array<std::size_t, kRefiners> situations = {
      partial_,
      hashOf({mainContexts_[0], partial_}) >> (64 - kRefinerBits),
      hashOf({mainContexts_[1], partial_, 1}) >> (64 - kRefinerBits),
  };
  opinions_[0] = blend;
  for (std::size_t i = 0; i < kRefiners; ++i) {
    opinions_[i + 1] =
        logit(std::clamp(refiners_[i].refine(blend, situations[i]), kMinRefined, 1.0f - kMinRefined));
  }
  p_ = std::clamp(logistic(lastMixer_.mix(opinions_, partial_)), kMinProbability, 1.0f - kMinProbability);
}

void FieldModel::readForecast(float* inputs) const {
  inputs[0] = inputs[1] = 0.0f;
  if (forecast_.empty()) return;
  // The values that agree with the bits so far: first those with a 0 next, then those with a 1.
  const std::size_t half = std::size_t{1} << (options_.bits - bitsSeen_ - 1);
  const float* const values = &forecast_[(partial_ - (std::size_t{1} << bitsSeen_)) * 2 * half];
  float zeros = kMinForecast, ones = kMinForecast;
  for (std::size_t i = 0; i < half; ++i) {
    zeros += values[i];
    ones += values[half + i];
  }
  inputs[0] = naturalLog(ones / zeros);
  inputs[1] = (ones / (ones + zeros) - 0.5f) * 2.0f;
}

// Start from the network's log odds. Each context can learn an offset for
// the current prefix, for example when the forecast misses a register that
// has to be restored at the end of a function. Keep both versions for the mixer.
void FieldModel::correctForecast(float* inputs) {
  float sum = 0.7f * inputs[0];
  for (std::size_t i = 0; i < clues_.size(); ++i) {
    const auto slot = hashOf({clues_[i], partial_}) >> (64 - kCorrectionBits);
    active_[i] = &corrections_[slot];
    sum += active_[i]->weight;
  }
  inputs[2] = std::clamp(sum, -12.0f, 12.0f);
  corrected_ = logistic(inputs[2]);
  inputs[3] = corrected_ * 2.0f - 1.0f;
}

void FieldModel::update(int bit) {
  if (options_.correctForecast) {
    const float error = static_cast<float>(bit) - corrected_;
    for (auto* value : active_) {
      value->squares = std::min(120.0f, value->squares + error * error);
      value->weight += 0.25f * error / std::sqrt(1.0f + value->squares);
    }
  }
  for (Mixer& mixer : mixers_) {
    const auto trained = static_cast<float>(mixer.timesTrained());
    mixer.update(inputs_, bit, kRate * (1.0f + kNewSetBoost / (1.0f + trained / kNewSetFade)));
  }
  for (Mixer& mixer : secondMixers_) mixer.update(results_, bit, kSecondRate);
  for (Refiner& refiner : refiners_) refiner.update(bit);
  lastMixer_.update(opinions_, bit, kLastRate);
  for (ContextPredictor& context : contexts_) context.update(bit);
  for (LearnedChance* const chance : usedGuesses_) {
    if (chance) chance->update(bit, kMinGuessChance);
  }
  if (options_.scorer) options_.scorer->update(bit);

  partial_ = partial_ << 1 | static_cast<std::uint32_t>(bit);
  if (++bitsSeen_ < options_.bits) {
    predict();
  } else {
    end();
  }
}

void FieldModel::end() {
  // ContextPredictor expects whole bytes: the symbol makes up the top bits.
  const auto byte = static_cast<std::uint8_t>(partial_ << (8 - options_.bits));
  if (options_.correctForecast && !forecast_.empty()) values_.update(partial_ - (1u << options_.bits));
  for (ContextPredictor& context : contexts_) context.endByte(byte);
}

}  // namespace silpack
