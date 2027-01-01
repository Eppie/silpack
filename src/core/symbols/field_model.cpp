#include "core/symbols/field_model.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

#include "core/attributes.h"
#include "core/hash.h"
#include "core/model/stretch_squash.h"

namespace silpack {
namespace {

constexpr float kFirstWeightSum = 0.6f;  // of all contexts together
constexpr float kRate = 0.0015f;
constexpr float kNewSetBoost = 6.0f;   // extra rate for weights that had little training
constexpr float kNewSetFade = 500.0f;  // bits
constexpr float kSecondRate = 0.002f;
constexpr float kLastRate = 0.0002f;
constexpr float kBias = 0.4f;
constexpr float kMinGuessProbability = 1e-5f;
constexpr float kMinApmProbability = 1e-6f;
constexpr float kMinForecast = 1e-7f;
constexpr float kMinProbability = 1.0f / (1 << 20);

constexpr int kApmContextBits = 16;
constexpr std::size_t kGuessInputs = 2;
constexpr std::size_t kForecastInputs = 2;
constexpr std::size_t kCorrectionInputs = 4;
constexpr int kCorrectionBits = 20;
constexpr float kCorrectionRate = 0.25f;
constexpr std::size_t kHistoryTime = 1000;  // roughly how many nanoseconds ValueHistory needs
constexpr std::size_t kGuessPatterns = 32;  // which of the first five guesses there are

std::size_t roundUp(std::size_t n) { return (n + Mixer::kLanes - 1) / Mixer::kLanes * Mixer::kLanes; }

}  // namespace

FieldModel::FieldModel(Options options)
    : options_(std::move(options)),
      apms_(makeProbabilityMaps(kApmCount, std::size_t{1} << kApmContextBits)),
      opinions_(Mixer::kLanes),
      lastMixer_(Mixer::kLanes, 256, 1.0f / (1 + kApmCount)) {
  if (options_.usesForecast || options_.scorer) calibration_.emplace(4);
  if (options_.correctForecast) correction_.emplace(kCorrectionBits, kCorrectionRate);
}

void FieldModel::allocate(const Situation& situation) {
  const std::size_t contexts = situation.contexts.size();
  const std::size_t guesses = situation.guesses.size();
  for (std::size_t i = 0; i < contexts; ++i) contexts_.emplace_back(false, options_.tableBits);
  guessProbabilities_.resize(guesses * Guess::kSituations * 8 * 2);
  guesses_.resize(guesses);
  usedGuesses_.resize(guesses);

  constexpr std::size_t kBiasInputs = 1;
  const std::size_t fromCandidates = options_.scorer ? options_.scorer->inputs() : 0;
  nextInputs_.resize(roundUp(contexts * ContextPredictor::kInputs + guesses * kGuessInputs + fromCandidates +
                             (options_.usesForecast ? kForecastInputs : 0) +
                             (options_.correctForecast ? kCorrectionInputs : 0) + kBiasInputs));
  inputs_.resize(nextInputs_.size());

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
  if (options_.usesForecast && !forecast.empty()) {
    forecastTree_.set(forecast);
    highest_ = *std::max_element(forecast.begin(), forecast.end());
  }
  if (mixers_.empty()) allocate(situation);

  const std::uint64_t* const contexts = situation.contexts.begin();
  partial_ = 1;
  bitsSeen_ = 0;
  if (options_.correctForecast) {
    clues_.clear();
    for (auto set : situation.sets) clues_.push_back(hashOf({clues_.size(), set}));
    for (auto key : situation.contexts) clues_.push_back(hashOf({clues_.size(), key}));
    correction_->begin(clues_);
  }
  const bool usesHistory = correction_ && !forecast_.empty();
  const std::size_t time =
      contexts_.size() * ContextPredictor::kBitTime + correctionTime() + (usesHistory ? kHistoryTime : 0);
  std::atomic<std::size_t> known{0};  // how many of the contexts have occurred before
  myTeam().run(time, [&](std::size_t share, std::size_t shares) {
    if (usesHistory && share == shares - 1) values_.begin(clues_, forecast_);
    const Range some = ContextPredictor::shareOfAll(contexts_.size(), share, shares);
    for (std::size_t i = some.begin; i < some.end; ++i) contexts_[i].setContext(hashOf({i, contexts[i]}));
    for (std::size_t i = some.begin; i < some.end; ++i) contexts_[i].beginByte();
    ContextPredictor::prepareInputs(contexts_, some, partial_, nextInputs_.data());
    if (correction_) correction_->lookUp(shareOf(correction_->groups(), share, shares), partial_);
    std::size_t seen = 0;
    for (std::size_t i = some.begin; i < some.end; ++i) seen += contexts_[i].seenBefore();
    known.fetch_add(seen, std::memory_order_relaxed);
  });
  mainContexts_ = {contexts[0], contexts_.size() > 1 ? contexts[1] : 0};

  std::size_t pattern = 0;
  for (std::size_t i = 0; i < guesses_.size(); ++i) {
    guesses_[i] = situation.guesses.begin()[i];
    if (guesses_[i].value >= 0) pattern |= std::size_t{1} << std::min<std::size_t>(i, 4);
  }

  std::copy(situation.sets.begin(), situation.sets.end(), sets_.begin());
  sets_[sets_.size() - 2] = known;
  sets_[sets_.size() - 1] = pattern;
  for (std::size_t i = 0; i < mixers_.size(); ++i) mixers_[i].prefetch(bitSlot(sets_[i]));
  predict();
}

BitProbability32 FieldModel::p1() const {
  return static_cast<BitProbability32>(static_cast<double>(p_) * 4294967296.0);
}

std::size_t FieldModel::mixTime() const { return mixers_.size() * inputs_.size() / 40; }

std::size_t FieldModel::correctionTime() const {
  return correction_ ? correction_->groups() * LogOddsCorrection::kGroupTime : 0;
}

void FieldModel::predict() {
  std::swap(inputs_, nextInputs_);
  float* next = inputs_.data() + contexts_.size() * ContextPredictor::kInputs;

  const int bitsLeft = options_.bits - bitsSeen_;
  for (std::size_t i = 0; i < guesses_.size(); ++i, next += kGuessInputs) {
    usedGuesses_[i] = nullptr;
    next[0] = next[1] = 0.0f;
    if (guesses_[i].value < 0) continue;
    const std::uint32_t value = static_cast<std::uint32_t>(guesses_[i].value) | 1u << options_.bits;
    if (value >> bitsLeft != partial_) continue;
    const std::size_t bit = value >> (bitsLeft - 1) & 1;
    usedGuesses_[i] = &guessProbabilities_[((i * Guess::kSituations + guesses_[i].situation) * 8 +
                                            static_cast<std::size_t>(bitsSeen_)) *
                                               2 +
                                           bit];
    next[0] = stretch(usedGuesses_[i]->p1());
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
  const float* const predictions = next;
  if (options_.usesForecast) {
    readForecast(next);
    if (options_.correctForecast) {
      correctForecast(next);
      if (!forecast_.empty())
        values_.predict(next + kForecastInputs + 2, partial_);
      else
        next[kForecastInputs + 2] = next[kForecastInputs + 3] = 0;
      next += kCorrectionInputs;
    }
    next += kForecastInputs;
  }
  *next = kBias;

  myTeam().run(mixTime(), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(mixers_.size(), share, shares);
    for (std::size_t i = some.begin; i < some.end; ++i)
      results_[i] = mixers_[i].mix(inputs_, bitSlot(sets_[i]));
  });
  const auto position = static_cast<std::size_t>(bitsSeen_);
  const float blend =
      (secondMixers_[0].mix(results_, partial_) + secondMixers_[1].mix(results_, sets_[0] * 8 + position)) *
      0.5f;

  const std::array<std::size_t, kApmCount> apmIndices = {
      partial_,
      hashOf({mainContexts_[0], partial_}) >> (64 - kApmContextBits),
      hashOf({mainContexts_[1], partial_, 1}) >> (64 - kApmContextBits),
  };
  opinions_[0] = blend;
  for (std::size_t i = 0; i < kApmCount; ++i) {
    opinions_[i + 1] = stretch(
        std::clamp(apms_[i].predict(blend, apmIndices[i]), kMinApmProbability, 1.0f - kMinApmProbability));
  }
  lastMixer_.mix(opinions_, partial_);
  p_ = std::clamp(lastMixer_.probability(), kMinProbability, 1.0f - kMinProbability);
  if (calibration_) {
    const auto n = contexts_.size() * ContextPredictor::kInputs;
    calibration_->begin(p_, partial_, sets_[sets_.size() - 2], sets_.back(), std::span(inputs_).first(n),
                        results_);
    if (options_.usesForecast && !forecast_.empty()) {
      const float mass = forecastTree_.prefixMass(partial_);
      calibration_->consider(predictions[0], mass, highest_);
      if (options_.correctForecast) calibration_->consider(predictions[4], mass, highest_);
    }
    if (options_.scorer) {
      // Each candidate feature gives two inputs, followed by one joint pair.
      // Compare their net support with the odds from scoring them together.
      const auto scorer = std::span(predictions - options_.scorer->inputs(), options_.scorer->inputs());
      const std::size_t features = scorer.size() / 2 - 1;
      float agreement = 0.0f;
      for (std::size_t i = 0; i < features; ++i) agreement += scorer[2 * i];
      const float odds = scorer[features * 2];
      const float uncertainty = 1 / (1 + std::abs(agreement));
      const float confidence = squash(std::abs(odds));
      calibration_->consider(odds, uncertainty, confidence);
      calibration_->consider(agreement * 0.1f, uncertainty, confidence);
    }
    p_ = std::clamp(calibration_->prediction(), kMinProbability, 1.0f - kMinProbability);
  }
}

void FieldModel::readForecast(float* inputs) const {
  inputs[0] = inputs[1] = 0.0f;
  if (forecast_.empty()) return;
  const float zeros = kMinForecast + forecastTree_.prefixMass(partial_ * 2);
  const float ones = kMinForecast + forecastTree_.prefixMass(partial_ * 2 + 1);
  inputs[0] = naturalLog(ones / zeros);
  inputs[1] = (ones / (ones + zeros) - 0.5f) * 2.0f;
}

// Start from the network's log odds. Each context can learn an offset for
// the current prefix, for example when the forecast misses a register that
// has to be restored at the end of a function. Keep both versions for the mixer.
void FieldModel::correctForecast(float* inputs) {
  float sum = 0.7f * inputs[0];
  sum += correction_->sum();
  inputs[2] = std::clamp(sum, -12.0f, 12.0f);
  corrected_ = squash(inputs[2]);
  inputs[3] = corrected_ * 2.0f - 1.0f;
}

void FieldModel::update(int bit) {
  float feedbackFraction = 0.0f, combined = 0.5f, rate = kRate;
  if (calibration_) {
    calibration_->learn(bit, p_);
    // Only fields with a forecast or candidate scores use this adjustment.
    // Let the error from their joint prediction guide half of each update.
    feedbackFraction = 0.5f;
    combined = squash(opinions_[0]);
    rate *= Mixer::inputScale(inputs_);
  }
  partial_ = partial_ << 1 | static_cast<std::uint32_t>(bit);
  const bool ends = ++bitsSeen_ == options_.bits;
  // ContextPredictor expects whole bytes: the symbol makes up the top bits.
  const auto byte = static_cast<std::uint8_t>(partial_ << (8 - options_.bits));
  const std::size_t time = contexts_.size() * ContextPredictor::kBitTime + 2 * mixTime() + correctionTime();
  // Each thread trains the mixers whose results it is going to work out, since it has the weights.
  const std::size_t mixShares = myTeam().sharesFor(mixTime());
  myTeam().run(time, [&](std::size_t share, std::size_t shares) SILPACK_HOT_PATH {
    const std::size_t users = std::min(mixShares, shares);
    const Range some = share < users ? shareOf(mixers_.size(), share, users) : Range{0, 0};
    for (std::size_t i = some.begin; i < some.end; ++i) {
      const auto trained = static_cast<float>(mixers_[i].timesTrained());
      const float step = rate * (1.0f + kNewSetBoost / (1.0f + trained / kNewSetFade));
      mixers_[i].update(inputs_, bit, step, feedbackFraction, combined);
      if (!ends) mixers_[i].prefetch(bitSlot(sets_[i]));
    }
    const Range contexts = ContextPredictor::shareOfAll(contexts_.size(), share, shares);
    for (std::size_t i = contexts.begin; i < contexts.end; ++i) contexts_[i].update(bit);
    if (ends) {
      for (std::size_t i = contexts.begin; i < contexts.end; ++i) contexts_[i].endByte(byte);
    } else {
      ContextPredictor::prepareInputs(contexts_, contexts, partial_, nextInputs_.data());
    }
    if (correction_) {
      const Range groups = shareOf(correction_->groups(), share, shares);
      correction_->train(groups, static_cast<float>(bit) - corrected_);
      if (!ends) correction_->lookUp(groups, partial_);
    }
    if (share == 0) updateOthers(bit);
    if (share == shares - 1 && ends && correction_ && !forecast_.empty())
      values_.update(partial_ - (1u << options_.bits));
  });
  if (options_.scorer) options_.scorer->update(bit);
  if (!ends) predict();
}

/// What takes little time.
void FieldModel::updateOthers(int bit) {
  for (Mixer& mixer : secondMixers_) mixer.update(results_, bit, kSecondRate);
  for (AdaptiveProbabilityMap& apm : apms_) apm.update(bit);
  lastMixer_.update(opinions_, bit, kLastRate);
  for (AdaptiveBitProbability* const probability : usedGuesses_) {
    if (probability) probability->update(bit, kMinGuessProbability);
  }
}

}  // namespace silpack
