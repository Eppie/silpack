#include "core/model/context_mixing_predictor.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <utility>

#include "core/attributes.h"
#include "core/contexts/shared_contexts.h"
#include "core/hash.h"
#include "core/model/float32x16.h"
#include "core/model/stretch_squash.h"

namespace silpack {
namespace {

constexpr float kFirstInitialWeight = 0.02f;
constexpr float kFirstRateBoost = 2.0f;     // extra rate at the start of the file, fading out
constexpr float kFirstRateFade = 50000.0f;  // bytes
constexpr float kFirstNewSetBoost = 1.0f;
constexpr float kLastRate = 0.0001f;
constexpr float kBias = 0.4f;
constexpr float kMinProbability = 1.0f / (1 << 22);

constexpr int kApmContextBits = 18;
constexpr float kMinForecast = 1.0f / 4096;

std::size_t roundUp(std::size_t n, std::size_t multiple) { return (n + multiple - 1) / multiple * multiple; }

std::size_t apmIndex(std::uint64_t situation, std::uint32_t partialByte) {
  return hashOf({situation, partialByte}) >> (64 - kApmContextBits);
}

Array<ContextPredictor> makePredictors(const Array<Context>& contexts, const FileModel& model) {
  Array<ContextPredictor> predictors;
  predictors.reserve(contexts.size());
  for (const Context& context : contexts)
    predictors.emplace_back(context.ignoresCase, model.tableBitsOf(context.name), model.tableWays());
  return predictors;
}

// Construct the large per-model tables in place.
Array<MatchModel> makeMatches(std::initializer_list<std::pair<std::size_t, int>> settings) {
  Array<MatchModel> matches;
  matches.reserve(settings.size());
  for (auto [length, misses] : settings) matches.emplace_back(length, misses);
  return matches;
}

std::size_t inputCount(std::size_t contexts, std::size_t matches, std::size_t forecasts) {
  constexpr std::size_t kBiasInputs = 1;
  return roundUp(
      contexts * ContextPredictor::kInputs + matches * MatchModel::kInputs + forecasts + kBiasInputs,
      Mixer::kLanes);
}

}  // namespace

SILPACK_MINSIZE ContextMixingPredictor::ContextMixingPredictor(ModelFactoryRef create, ByteView example)
    : model_(create(history_)),
      rates_(model_->learningRates()),
      contexts_(allContexts()),
      contextPredictors_(makePredictors(contexts_, *model_)),
      matches_(makeMatches({{5, 2}, {12, 2}, {24, 2}})),
      plainTextMatches_(model_->plainText() ? makeMatches({{12, 2}, {6, 1}}) : Array<MatchModel>{}),
      forecasts_(model_->byteForecasts()),
      contextValues_(contexts_.size()),
      inputs_(inputCount(contexts_.size(), matches_.size() + plainTextMatches_.size(),
                         forecasts_.size() * kForecastInputs)),
      nextInputs_(inputs_.size()),
      firstLayer_(firstLayerMixerContexts(), inputs_.size(), kFirstInitialWeight),
      secondLayer_(secondLayerMixerContexts(), firstLayer_.results().size(),
                   1.0f / static_cast<float>(firstLayer_.size())),
      apmContexts_(model_->apmContexts()),
      apmContextValues_(apmContexts_.size()),
      apms_(makeProbabilityMaps(kApmCount + apmContexts_.size(), std::size_t{1} << kApmContextBits,
                                rates_.apmRate)),
      lastMixer_(Mixer::kLanes, 256, 1.0f / static_cast<float>(1 + apms_.size())) {
  if (model_->calibrate()) calibration_.emplace(forecasts_.size());
  beginByte();
  predict();
  for (const auto byte : example) {
    for (int shift = 7; shift >= 0; --shift) update((byte >> shift) & 1);
  }
}

SILPACK_MINSIZE Array<Context> ContextMixingPredictor::allContexts() const {
  Array<Context> contexts;
  bindContexts(lastBytesContexts(), history_, contexts);  // first: knownLengths() counts on it
  bindContexts(patternContexts(), history_, contexts);
  std::ranges::move(matchContexts(), std::back_inserter(contexts));
  std::ranges::move(model_->contexts(), std::back_inserter(contexts));
  return contexts;
}

// The match models say themselves how far to trust them, going by how long the repeat is. In
// these contexts, that depends on what they expect.
SILPACK_MINSIZE Array<Context> ContextMixingPredictor::matchContexts() const {
  const auto expected = [this]() -> std::uint64_t {
    const MatchModel* match = activeMatch();
    return match ? 1u + *match->expectedByte() : 0u;
  };
  return {
      {"expected byte, length",
       [this, expected] {
         const MatchModel* match = activeMatch();
         return hashOf({expected(), match ? match->lengthLevel() : 0});
       }},
      {"expected byte, last 2 bytes",
       [this, expected] { return hashOf({expected(), history_.lastBytes() & 0xFFFF}); }},
      {"expected byte, unit", [this, expected] { return hashOf({expected(), model_->currentUnit()}); }},
      {"all expected bytes",
       [this] {
         std::uint64_t hash = 0;
         for (const MatchModel& match : matches_)
           hash = hashOf({hash, match.expectedByte() ? 1u + *match.expectedByte() : 0u});
         return hash;
       }},
  };
}

SILPACK_MINSIZE Array<MixerContext> ContextMixingPredictor::firstLayerMixerContexts() const {
  using Detail = MixerContext::Detail;
  Array<MixerContext> mixerContexts = {
      {"always the same", 1, [] { return std::size_t{0}; }, Detail::kNone},
      {"last byte", 256, [this] { return history_.lastBytes() & 0xFF; }, Detail::kMatch},
      {"byte before that", 256, [this] { return history_.lastBytes() >> 8 & 0xFF; }},
      {"longest context seen before", lastBytesContexts().size() + 1, [this] { return knownLengths(); },
       Detail::kMatchAndPosition},
      {"column", 64, [this] { return std::min<std::size_t>(history_.column() / 2, 63); }},
      {"length of the plain-text match", 5, [this] { return plainTextMatch(); }, Detail::kMatchAndBitsSoFar},
  };
  for (std::size_t which = 0; which < forecasts_.size(); ++which) {
    mixerContexts.push_back({"sureness of a forecast", kForecastLevels,
                             [this, which] { return forecastLevel(which); }, Detail::kBitsSoFar});
  }
  std::ranges::move(model_->firstLayerMixerContexts(), std::back_inserter(mixerContexts));
  return mixerContexts;
}

SILPACK_MINSIZE Array<MixerContext> ContextMixingPredictor::secondLayerMixerContexts() const {
  Array<MixerContext> mixerContexts = {
      {"length of the match", MatchModel::kLengthLevels, [this] { return longestMatch(); },
       MixerContext::Detail::kMatchAndPosition},
      {"last byte", 256, [this] { return history_.lastBytes() & 0xFF; }},
  };
  std::ranges::move(model_->secondLayerMixerContexts(), std::back_inserter(mixerContexts));
  return mixerContexts;
}

SILPACK_MINSIZE void ContextMixingPredictor::share(std::span<ContextMixingPredictor*> models) {
  auto& base = *models[0];
  for (auto layer : {&ContextMixingPredictor::firstLayer_, &ContextMixingPredictor::secondLayer_}) {
    Array<MixerLayer*> peers;
    for (auto* p : models) peers.push_back(&(p->*layer));
    MixerLayer::share(peers);
  }
  for (const auto group : {&ContextMixingPredictor::matches_, &ContextMixingPredictor::plainTextMatches_}) {
    for (std::size_t i = 0; i < (base.*group).size(); ++i) {
      Array<MatchModel*> matches;
      for (auto* p : models) matches.push_back(&(p->*group)[i]);
      MatchModel::share(matches);
    }
  }
  // Keep small tables and predictions of the local match models private.
  for (std::size_t i = 0; i < base.contexts_.size(); ++i) {
    const auto& c = base.contexts_[i];
    const int bits = base.contextPredictors_[i].tableBits();
    if (bits < 19 || c.name.starts_with("expected byte")) continue;
    auto common = ContextPredictor::sharedTable(std::min(24, bits + 4), 4);
    base.contextPredictors_[i].share(std::move(common));
  }
}

SILPACK_MINSIZE void ContextMixingPredictor::continueFrom(const ContextMixingPredictor& other) {
  const auto each = [](auto& own, const auto& others) {
    for (std::size_t i = 0; i < own.size(); ++i) own[i].continueFrom(others[i]);
  };
  history_ = other.history_;
  each(contextPredictors_, other.contextPredictors_);
  each(matches_, other.matches_);
  each(plainTextMatches_, other.plainTextMatches_);
  each(apms_, other.apms_);
  firstLayer_.continueFrom(other.firstLayer_);
  secondLayer_.continueFrom(other.secondLayer_);
  calibration_ = other.calibration_;
  forecasts_ = other.forecasts_;
  contextValues_ = other.contextValues_;
  inputs_ = other.inputs_;
  nextInputs_ = other.nextInputs_;
  apmContextValues_ = other.apmContextValues_;
  opinions_ = other.opinions_;
  lastMixer_ = other.lastMixer_;
  p_ = other.p_;
  at_ = other.at_;
}

void ContextMixingPredictor::publish(std::size_t from, std::size_t by) {
  firstLayer_.publish(from, by);
  secondLayer_.publish(from, by);
  for (std::size_t i = from; i < matches_.size(); i += by) matches_[i].publish();
  for (std::size_t i = from; i < plainTextMatches_.size(); i += by) plainTextMatches_[i].publish();
  for (std::size_t i = from; i < contextPredictors_.size(); i += by) contextPredictors_[i].publish();
}

BitProbability32 ContextMixingPredictor::p1() const {
  return static_cast<BitProbability32>(static_cast<double>(p_) * 4294967296.0);
}

void ContextMixingPredictor::update(int bit) {
  if (calibration_) calibration_->learn(bit, p_);
  const auto bytes = static_cast<float>(history_.bytes().size());
  const float slowing = (rates_.first - rates_.firstLate) / (1.0f + bytes / rates_.firstHalfway);
  float firstRate = (rates_.firstLate + slowing) * (1.0f + kFirstRateBoost / (1.0f + bytes / kFirstRateFade));
  MixerTraining training{.late = rates_.firstSetLate, .halfway = rates_.firstSetHalfway};
  if (rates_.feedbackFraction > 0.0f) {
    // Keep some independent error so the mixers remain useful on their own.
    training.feedbackFraction = rates_.feedbackFraction;
    training.combined = squash(opinions_[0]);
  }
  // Strong inputs can turn one shared error into a large step.
  if (rates_.normalize) firstRate *= Mixer::inputScale(inputs_);
  const std::uint32_t partialByte = at_.partialByte << 1 | static_cast<std::uint32_t>(bit);
  const bool byteEnds = at_.bitsSeen == 7;
  const BitPosition next = {partialByte, at_.bitsSeen + 1, matchedBit(partialByte)};
  // Each thread trains the mixers whose results it is going to work out, since it has the weights.
  const std::size_t mixShares = myTeam().sharesFor(mixTime());
  myTeam().run(contexts_.size() * ContextPredictor::kBitTime + 2 * mixTime(),
               [&](std::size_t share, std::size_t shares) SILPACK_HOT_PATH {
                 const std::size_t users = std::min(mixShares, shares);
                 if (share < users) {
                   const Range mixers = shareOf(firstLayer_.size(), share, users);
                   firstLayer_.update(inputs_, bit, firstRate, kFirstNewSetBoost, training, mixers);
                   if (!byteEnds) firstLayer_.prefetch(next, mixers);
                 }
                 const Range some = ContextPredictor::shareOfAll(contexts_.size(), share, shares);
                 for (std::size_t i = some.begin; i < some.end; ++i) contextPredictors_[i].update(bit);
                 if (byteEnds) {
                   const auto byte = static_cast<std::uint8_t>(partialByte);
                   for (std::size_t i = some.begin; i < some.end; ++i) contextPredictors_[i].endByte(byte);
                 } else {
                   ContextPredictor::prepareInputs(contextPredictors_, some, partialByte, nextInputs_.data());
                 }
                 if (share > 0) return;
                 secondLayer_.update(firstLayer_.results(), bit, rates_.second);
                 for (AdaptiveProbabilityMap& apm : apms_) apm.update(bit);
                 lastMixer_.update(opinions_, bit, kLastRate);
                 for (MatchModel& match : matches_) match.update(bit);
                 for (MatchModel& match : plainTextMatches_) match.update(bit);
               });

  at_.partialByte = partialByte;
  if (++at_.bitsSeen == 8) {
    endByte();
    beginByte();
  }
  predict();
}

void ContextMixingPredictor::endByte() {
  const auto byte = static_cast<std::uint8_t>(at_.partialByte);
  const Bytes* plainText = model_->plainText();
  const std::size_t plainTextSize = plainText ? plainText->size() : 0;
  history_.next(byte);
  model_->next(byte);
  for (MatchModel& match : matches_) match.next(history_.bytes());
  if (plainText && plainText->size() != plainTextSize) {
    for (MatchModel& match : plainTextMatches_) match.next(*plainText);
  }
  at_ = {};
}

void ContextMixingPredictor::beginByte() {
  takeForecasts();
  for (std::size_t i = 0; i < contexts_.size(); ++i) contextValues_[i] = contexts_[i].value();
  myTeam().run(contexts_.size() * ContextPredictor::kBitTime, [&](std::size_t share, std::size_t shares) {
    const Range some = ContextPredictor::shareOfAll(contexts_.size(), share, shares);
    for (std::size_t i = some.begin; i < some.end; ++i) contextPredictors_[i].setContext(contextValues_[i]);
    for (std::size_t i = some.begin; i < some.end; ++i) contextPredictors_[i].beginByte();
    ContextPredictor::prepareInputs(contextPredictors_, some, at_.partialByte, nextInputs_.data());
  });
  for (std::size_t i = 0; i < apmContexts_.size(); ++i)
    apmContextValues_[i] = hashOf({apmContexts_[i].value().value_or(0), i});
  firstLayer_.beginByte();
  secondLayer_.beginByte();
}

SILPACK_HOT_PATH void ContextMixingPredictor::predict() {
  const auto indices = apmIndices();
  const auto apmIndexFor = [&](std::size_t i) {
    return i < kApmCount ? indices[i] : apmIndex(apmContextValues_[i - kApmCount], at_.partialByte);
  };
  for (std::size_t i = 0; i < apms_.size(); ++i) apms_[i].prefetch(apmIndexFor(i));
  gatherInputs();
  at_.matched = matchedBit(at_.partialByte);
  myTeam().run(mixTime(), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(firstLayer_.size(), share, shares);
    if (at_.bitsSeen == 0) firstLayer_.prefetch(at_, some);
    firstLayer_.mix(inputs_, at_, some);
  });
  const auto firstResults = firstLayer_.results();
  const auto secondResults = secondLayer_.mix(firstResults, at_);

  float blend = 0.0f;
  for (const float result : secondResults) blend += result;
  blend /= static_cast<float>(secondLayer_.size());

  opinions_[0] = blend;
  for (std::size_t i = 0; i < apms_.size(); ++i) {
    const float mappedProbability = apms_[i].predict(blend, apmIndexFor(i));
    opinions_[i + 1] = stretch(std::clamp(mappedProbability, kMinProbability, 1.0f - kMinProbability));
  }
  lastMixer_.mix(opinions_, at_.partialByte);
  p_ = std::clamp(lastMixer_.probability(), kMinProbability, 1.0f - kMinProbability);
  if (calibration_) {
    const auto n = contextPredictors_.size() * ContextPredictor::kInputs;
    calibration_->begin(p_, at_.partialByte, knownLengths(), longestMatch(), std::span(inputs_).first(n),
                        firstResults, model_->predictionRole(), history_.lastBytes() & 255);
    const std::size_t bits = 8 - at_.bitsSeen;
    const std::size_t lo = (at_.partialByte << bits) & 255;
    const std::size_t hi = lo + (1u << bits);
    const float* odds =
        inputs_.data() + n + (matches_.size() + plainTextMatches_.size()) * MatchModel::kInputs;
    for (const Forecast& forecast : forecasts_) {
      const auto& sums = forecast.sums;
      const float mass = sums[256] > 0 ? (sums[hi] - sums[lo]) / sums[256] : 0;
      calibration_->consider(*odds, mass, forecast.highest);
      odds += kForecastInputs;
    }
    p_ = std::clamp(calibration_->prediction(), kMinProbability, 1.0f - kMinProbability);
  }
}

std::size_t ContextMixingPredictor::mixTime() const { return firstLayer_.size() * inputs_.size() / 40; }

/// Adds the other inputs to those from the contexts.
void ContextMixingPredictor::gatherInputs() {
  std::swap(inputs_, nextInputs_);
  float* next = inputs_.data() + contextPredictors_.size() * ContextPredictor::kInputs;
  for (MatchModel& match : matches_) {
    match.predict(at_.partialByte, true, next);
    next += MatchModel::kInputs;
  }
  for (MatchModel& match : plainTextMatches_) {
    match.predict(at_.partialByte, model_->insidePlainText(), next);
    next += MatchModel::kInputs;
  }
  for (const Forecast& forecast : forecasts_) {
    const float x = stretch(std::clamp(forecastP1(forecast), kMinForecast, 1.0f - kMinForecast));
    *next++ = x;
    *next++ = std::clamp(x, -2.0f, 2.0f);
  }
  *next = kBias;
}

const MatchModel* ContextMixingPredictor::activeMatch() const {
  const auto isActive = [](const MatchModel& match) { return match.expectedByte().has_value(); };
  const auto found = std::find_if(matches_.rbegin(), matches_.rend(), isActive);
  return found == matches_.rend() ? nullptr : &*found;
}

std::size_t ContextMixingPredictor::matchedBit(std::uint32_t partialByte) const {
  const MatchModel& match = matches_[1].expectedByte() ? matches_[1] : matches_[0];
  const auto bit = match.expectedBit(partialByte);
  return bit ? 1 + static_cast<std::size_t>(*bit) : 0;
}

std::array<std::size_t, ContextMixingPredictor::kApmCount> ContextMixingPredictor::apmIndices() const {
  const std::uint64_t bytes = history_.lastBytes();
  return {
      (bytes & 0xFF) << 8 | at_.partialByte,
      apmIndex(bytes & 0xFFFF, at_.partialByte),
      apmIndex(bytes & 0xFFFFFF, at_.partialByte),
      apmIndex(model_->currentUnit(), at_.partialByte),
  };
}

void ContextMixingPredictor::takeForecasts() {
  for (std::size_t which = 0; which < forecasts_.size(); ++which) {
    Forecast& forecast = forecasts_[which];
    const std::span<const float> probabilities = model_->byteForecast(which);
    float sum = 0.0f;
    for (std::size_t i = 0; i < 256; ++i) {
      forecast.sums[i] = sum;
      sum += probabilities[i];
    }
    forecast.highest = std::max(0.0f, largest(probabilities.data(), 256));
    forecast.sums[256] = sum;
  }
}

float ContextMixingPredictor::forecastP1(const Forecast& forecast) const {
  const std::size_t bitsLeft = 8 - at_.bitsSeen;
  const std::size_t low = (at_.partialByte << bitsLeft) & 0xFF;
  const std::size_t high = low + (std::size_t{1} << bitsLeft);
  const std::size_t middle = low + (std::size_t{1} << (bitsLeft - 1));
  const float all = forecast.sums[high] - forecast.sums[low];
  return all > 0.0f ? (forecast.sums[high] - forecast.sums[middle]) / all : 0.5f;
}

std::size_t ContextMixingPredictor::forecastLevel(std::size_t which) const {
  const auto level =
      static_cast<std::size_t>(forecasts_[which].highest * static_cast<float>(kForecastLevels));
  return std::min(level, kForecastLevels - 1);
}

std::size_t ContextMixingPredictor::knownLengths() const {
  const std::size_t lengths = lastBytesContexts().size();
  std::size_t known = 0;
  while (known < lengths && contextPredictors_[known].seenBefore()) ++known;
  return known;
}

std::size_t ContextMixingPredictor::longestMatch() const {
  std::size_t longest = 0;
  for (const MatchModel& match : matches_) longest = std::max(longest, match.lengthLevel());
  return longest;
}

std::size_t ContextMixingPredictor::plainTextMatch() const {
  if (!model_->insidePlainText() || plainTextMatches_.empty() || !plainTextMatches_[0].expectedByte())
    return 0;
  return 1 + std::min<std::size_t>(plainTextMatches_[0].lengthLevel() / 8, 3);
}

}  // namespace silpack
