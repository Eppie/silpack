#include "model/blended_predictor.h"

#include <algorithm>
#include <cmath>

#include "contexts/context.h"
#include "hash.h"
#include "model/logistic.h"

namespace xmlpack {
namespace {

constexpr float kFirstInitialWeight = 0.02f;
constexpr float kFirstRate = 0.001f;
constexpr float kFirstRateBoost = 2.0f;  // extra rate at the start of the file, fading out
constexpr float kFirstRateFade = 50000.0f;   // bytes
constexpr float kNewSetFade = 5000.0f;       // bits; sets start at double the rate
constexpr float kSecondRate = 0.002f;
constexpr float kLastRate = 0.0001f;
constexpr float kBias = 0.4f;
constexpr float kMinProbability = 1.0f / (1 << 22);

constexpr int kRefinerBits = 18;

// The numbers of weight sets, in the order of firstLayerSets() and secondLayerSets().
constexpr std::array<std::size_t, 14> kFirstSets = {
    4 * 256, 256 * 3, 256 * 8, 16 * 16, 128 * 8, 256 * 8, 32 * 8, 1,
    64 * 8,  256 * 16, 1024 * 4, 1024 * 4, 32 * 4 * 8, 32 * 256};
constexpr std::array<std::size_t, 4> kSecondSets = {4 * 256, 256 * 8, 32 * 32, 256 * 4};

std::size_t roundUp(std::size_t n, std::size_t multiple) { return (n + multiple - 1) / multiple * multiple; }

std::size_t refinerSlot(std::uint64_t situation, std::uint32_t partialByte) {
  return hashOf({situation, partialByte}) >> (64 - kRefinerBits);
}

}  // namespace

BlendedPredictor::BlendedPredictor() : lastMixer_(Mixer::kLanes, 256, 1.0f / (1 + kRefiners)) {
  for (const auto contexts :
       {lastBytesContexts(), patternContexts(), xmlContexts(), wordContexts(), dataContexts()}) {
    for (const Context& context : contexts) contexts_.emplace_back(context);
  }
  for (const std::size_t minLength : {5u, 12u, 24u}) matches_.emplace_back(minLength, 2);
  plainTextMatches_.emplace_back(12, 2);
  plainTextMatches_.emplace_back(6, 1);

  const std::size_t inputs = contexts_.size() * ContextPredictor::kInputs +
                             (matches_.size() + plainTextMatches_.size()) * MatchModel::kInputs + 1;
  inputs_.resize(roundUp(inputs, Mixer::kLanes));

  for (const std::size_t sets : kFirstSets) firstLayer_.emplace_back(inputs_.size(), sets, kFirstInitialWeight);
  for (const std::size_t sets : kSecondSets) {
    secondLayer_.emplace_back(firstResults_.size(), sets, 1.0f / kFirstLayer);
  }
  refiners_.assign(kRefiners, Refiner(std::size_t{1} << kRefinerBits));

  beginByte();
  predict();
}

Probability BlendedPredictor::p1() const {
  return static_cast<Probability>(static_cast<double>(p_) * 4294967296.0);
}

void BlendedPredictor::update(int bit) {
  const auto bytes = static_cast<float>(document_.bytes().size());
  const float rate = kFirstRate * (1.0f + kFirstRateBoost / (1.0f + bytes / kFirstRateFade));
  for (Mixer& mixer : firstLayer_) {
    const auto trained = static_cast<float>(mixer.timesTrained());
    mixer.update(inputs_, bit, rate * (1.0f + 1.0f / (1.0f + trained / kNewSetFade)));
  }
  for (Mixer& mixer : secondLayer_) mixer.update(firstResults_, bit, kSecondRate);
  for (Refiner& refiner : refiners_) refiner.update(bit);
  lastMixer_.update(opinions_, bit, kLastRate);

  for (ContextPredictor& context : contexts_) context.update(bit);
  for (MatchModel& match : matches_) match.update(bit);
  for (MatchModel& match : plainTextMatches_) match.update(bit);

  partialByte_ = partialByte_ << 1 | static_cast<std::uint32_t>(bit);
  if (++bitsSeen_ == 8) {
    const auto byte = static_cast<std::uint8_t>(partialByte_);
    for (ContextPredictor& context : contexts_) context.endByte(byte);

    const std::size_t plainTextSize = document_.words().plainText().size();
    document_.next(byte);
    for (MatchModel& match : matches_) match.next(document_.bytes());
    if (document_.words().plainText().size() != plainTextSize) {
      for (MatchModel& match : plainTextMatches_) match.next(document_.words().plainText());
    }
    partialByte_ = 1;
    bitsSeen_ = 0;
    beginByte();
  }
  predict();
}

void BlendedPredictor::beginByte() {
  std::size_t i = 0;
  for (const auto contexts :
       {lastBytesContexts(), patternContexts(), xmlContexts(), wordContexts(), dataContexts()}) {
    for (const Context& context : contexts) contexts_[i++].beginByte(context.value(document_));
  }

  knownLengths_ = 0;
  while (knownLengths_ < lastBytesContexts().size() && contexts_[knownLengths_].seenBefore()) ++knownLengths_;

  const XmlState& xml = document_.xml();
  const WordState& words = document_.words();
  part_ = static_cast<std::size_t>(document_.part());
  elementClass_ = hashOf({xml.openElement(0), part_}) >> 56;
  if (document_.part() == Document::Part::kText) {
    const std::size_t separator = words.separator() == ' ' ? 1 : words.separator() == ',' ? 2 : 0;
    wordClass_ = std::min<std::size_t>(words.letters().size(), 15) * 8 + separator * 2 + (words.previous(1) != 0);
  } else {
    wordClass_ = 128 + part_ * 16 + (xml.insideValue() ? std::min<std::size_t>(xml.valueLength(), 15) : 0);
  }
}

void BlendedPredictor::predict() {
  gatherInputs();
  const std::size_t matched = matchedBit();

  const auto firstSets = firstLayerSets(matched);
  for (std::size_t i = 0; i < kFirstLayer; ++i) firstResults_[i] = firstLayer_[i].mix(inputs_, firstSets[i]);

  const auto secondSets = secondLayerSets(matched);
  float blend = 0.0f;
  for (std::size_t i = 0; i < kSecondLayer; ++i) blend += secondLayer_[i].mix(firstResults_, secondSets[i]);
  blend /= kSecondLayer;

  const auto situations = refinerSituations();
  opinions_[0] = blend;
  for (std::size_t i = 0; i < kRefiners; ++i) {
    const float refined = refiners_[i].refine(blend, situations[i]);
    opinions_[i + 1] = logit(std::clamp(refined, kMinProbability, 1.0f - kMinProbability));
  }
  p_ = std::clamp(logistic(lastMixer_.mix(opinions_, partialByte_)), kMinProbability, 1.0f - kMinProbability);
}

void BlendedPredictor::gatherInputs() {
  float* next = inputs_.data();
  for (ContextPredictor& context : contexts_) {
    context.predict(partialByte_, next);
    next += ContextPredictor::kInputs;
  }
  for (MatchModel& match : matches_) {
    match.predict(partialByte_, true, next);
    next += MatchModel::kInputs;
  }
  for (MatchModel& match : plainTextMatches_) {
    match.predict(partialByte_, document_.part() == Document::Part::kText, next);
    next += MatchModel::kInputs;
  }
  *next = kBias;
}

std::size_t BlendedPredictor::matchedBit() const {
  const MatchModel& match = matches_[1].expectedByte() ? matches_[1] : matches_[0];
  const auto bit = match.expectedBit(partialByte_);
  return bit ? 1 + static_cast<std::size_t>(*bit) : 0;
}

std::array<std::size_t, BlendedPredictor::kFirstLayer> BlendedPredictor::firstLayerSets(std::size_t matched) const {
  const XmlState& xml = document_.xml();
  const std::uint64_t bytes = document_.lastBytes();
  const auto kind = static_cast<std::size_t>(document_.tar().fileKind());
  const std::size_t valueLength = xml.insideValue() ? std::min<std::size_t>(xml.valueLength(), 7) : 0;

  std::size_t plainMatch = 0;
  if (document_.part() == Document::Part::kText && plainTextMatches_[0].expectedByte()) {
    plainMatch = 1 + std::min<std::size_t>(plainTextMatches_[0].lengthLevel() / 8, 3);
  }
  const std::uint64_t subject =
      document_.part() == Document::Part::kText ? document_.words().previous(1) : xml.field();

  return {
      part_ * 256 + partialByte_,
      (bytes & 0xFF) * 3 + matched,
      (bytes >> 8 & 0xFF) * 8 + bitsSeen_,
      knownLengths_ * 16 + matched * 4 + bitsSeen_ / 2,
      elementClass_ % 128 * 8 + bitsSeen_,
      wordClass_ * 8 + bitsSeen_,
      (part_ * 8 + valueLength) * 8 + bitsSeen_,
      0,
      std::min<std::size_t>(document_.column() / 2, 63) * 8 + bitsSeen_,
      partialByte_ * 16 + plainMatch * 3 + matched,
      (hashOf({xml.recentTag(0)}) >> 54) * 4 + part_,
      (hashOf({subject}) >> 54) * 4 + matched,
      (kind * 4 + part_) * 8 + bitsSeen_,
      kind * 256 + partialByte_,
  };
}

std::array<std::size_t, BlendedPredictor::kSecondLayer> BlendedPredictor::secondLayerSets(
    std::size_t matched) const {
  std::size_t longestMatch = 0;
  for (const MatchModel& match : matches_) longestMatch = std::max(longestMatch, match.lengthLevel());
  return {
      part_ * 256 + partialByte_,
      elementClass_ * 8 + bitsSeen_,
      longestMatch * 32 + matched * 8 + bitsSeen_,
      (document_.lastBytes() & 0xFF) * 4 + bitsSeen_ / 2,
  };
}

std::array<std::size_t, BlendedPredictor::kRefiners> BlendedPredictor::refinerSituations() const {
  const std::uint64_t bytes = document_.lastBytes();
  const std::uint64_t unit = document_.part() == Document::Part::kText ? document_.words().current()
                                                                       : document_.xml().sinceBracket();
  return {
      (bytes & 0xFF) << 8 | partialByte_,
      refinerSlot(bytes & 0xFFFF, partialByte_),
      refinerSlot(bytes & 0xFFFFFF, partialByte_),
      refinerSlot(unit, partialByte_),
  };
}

}  // namespace xmlpack
