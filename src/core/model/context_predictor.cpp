#include "core/model/context_predictor.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <new>
#include <vector>

namespace silpack {
namespace {

constexpr int kTableBits = 20;

// The nth update moves the probability by 1 / (n + offset).
constexpr float kRateOffset = 3.5f;
constexpr std::uint8_t kCountLimit = 255;

constexpr std::size_t kFadedCounts = 16;
constexpr std::size_t kConfidenceLevels = 12;
constexpr int kLogitLevels = 33;
constexpr float kLogitSpacing = 0.6f;
constexpr std::size_t kRepeatLevels = 32;

std::size_t historyIndex(std::size_t zeros, std::size_t ones, std::size_t lastTwo) {
  return (zeros * kFadedCounts + ones) * 4 + lastTwo;
}

std::size_t confidenceLevel(std::uint8_t count) {
  if (count <= 4) return count < 2 ? 0 : count - 1u;
  if (count <= 5) return 4;
  if (count <= 7) return 5;
  if (count <= 11) return 6;
  if (count <= 19) return 7;
  if (count <= 31) return 8;
  if (count < 100) return 9;
  return count < 250 ? 10 : 11;
}

/// logit() of every value a counter can have.
const std::vector<float> kCounterLogits = [] {
  std::vector<float> logits(1 << 16);
  for (std::size_t i = 1; i < logits.size(); ++i) logits[i] = logit(static_cast<float>(i) / 65536.0f);
  return logits;
}();

/// Position of `partialByte` among the 15 counters of its half.
std::size_t counterIndex(std::uint32_t partialByte) {
  if (partialByte < 16) return partialByte - 1;
  const int bitsInHalf = std::bit_width(partialByte) - 5;
  return ((1u << bitsInHalf) | (partialByte & ((1u << bitsInHalf) - 1))) - 1;
}

}  // namespace

ContextPredictor::ContextPredictor(const Context& context)
    : ignoresCase_(context.ignoresCase),
      // All zeros means unused. The system only provides memory for the parts that get used.
      table_(static_cast<Slot*>(std::calloc(std::size_t{1} << kTableBits, sizeof(Slot)))),
      byBitHistory_(kFadedCounts * kFadedCounts * 4),
      byConfidence_(kConfidenceLevels * kLogitLevels),
      byRepeats_(kRepeatLevels * 8 * 2) {
  if (!table_) throw std::bad_alloc();
  for (std::size_t zeros = 0; zeros < kFadedCounts; ++zeros) {
    for (std::size_t ones = 0; ones < kFadedCounts; ++ones) {
      const auto z = static_cast<float>(zeros * zeros);
      const auto o = static_cast<float>(ones * ones);
      for (std::size_t lastTwo = 0; lastTwo < 4; ++lastTwo) {
        byBitHistory_.set(historyIndex(zeros, ones, lastTwo), (o + 0.4f) / (z + o + 0.8f));
      }
    }
  }
  for (std::size_t level = 0; level < kConfidenceLevels; ++level) {
    for (int i = 0; i < kLogitLevels; ++i) {
      byConfidence_.set(level * kLogitLevels + static_cast<std::size_t>(i),
                        logistic(static_cast<float>(i - kLogitLevels / 2) * kLogitSpacing));
    }
  }
}

void ContextPredictor::beginByte(std::optional<std::uint64_t> context) {
  context_ = context;
  firstHalf_ = slot_ = context ? &findSlot(*context) : nullptr;
}

ContextPredictor::Slot& ContextPredictor::findSlot(std::uint64_t key) {
  key *= 0x9E3779B97F4A7C15;
  key ^= key >> 31;
  key *= 0xD6E8FEB86659FD93;
  const std::uint64_t index = (key >> 40) & ((std::uint64_t{1} << kTableBits) - 1);
  const std::uint32_t owner = static_cast<std::uint32_t>(key) | 1;

  Slot& first = table_[index];
  Slot& second = table_[index ^ 1];
  if (first.owner == owner) return first;
  if (second.owner == owner) return second;
  // Take over whichever of the two was used less.
  Slot& victim = first.counters[0].count <= second.counters[0].count ? first : second;
  victim = Slot{};
  victim.owner = owner;
  return victim;
}

void ContextPredictor::predict(std::uint32_t partialByte, float* inputs) {
  std::fill_n(inputs, kInputs, 0.0f);
  counter_ = nullptr;
  bitHistory_.reset();
  confidence_.reset();
  repeats_.reset();
  if (!context_) return;

  // Upper and lower case letters differ in one bit, 0x20. To ignore case, let both share
  // their statistics from there on.
  const auto shared = [&](std::uint32_t bits, std::uint32_t caseBit, std::uint32_t letterBit) {
    return ignoresCase_ && (bits & ~(caseBit | (caseBit - 1))) == letterBit ? bits & ~caseBit : bits;
  };
  if (partialByte >= 16 && partialByte < 32) {
    slot_ = &findSlot(*context_ + shared(partialByte, 2, 0b10100) * 0x9E3779B97F4A7C15);
  }
  const std::uint32_t bits =
      partialByte >= 8 && partialByte < 16 ? shared(partialByte, 1, 0b1010) : partialByte;
  counter_ = &slot_->counters[counterIndex(bits)];

  if (counter_->count > 0) {
    const float x = kCounterLogits[counter_->p1];
    const auto n = static_cast<float>(counter_->count);
    inputs[0] = x * (n + 0.5f) / (n + 1.5f);

    bitHistory_ = historyIndex(counter_->zeros, counter_->ones, counter_->lastTwo);
    inputs[1] = byBitHistory_.logitAt(*bitHistory_);

    const int center = kLogitLevels / 2;
    const auto level = std::clamp(static_cast<int>(std::lround(x / kLogitSpacing)), -center, center) + center;
    confidence_ = confidenceLevel(counter_->count) * kLogitLevels + static_cast<std::size_t>(level);
    inputs[2] = byConfidence_.logitAt(*confidence_);
  }

  const int bitsSeen = std::bit_width(partialByte) - 1;
  if (firstHalf_->repeats > 0 && (firstHalf_->lastByte | 0x100u) >> (8 - bitsSeen) == partialByte) {
    const std::size_t expectedBit = (firstHalf_->lastByte >> (7 - bitsSeen)) & 1u;
    const std::size_t times = std::min<std::size_t>(firstHalf_->repeats, kRepeatLevels - 1);
    repeats_ = (times * 8 + static_cast<std::size_t>(bitsSeen)) * 2 + expectedBit;
    inputs[3] = byRepeats_.logitAt(*repeats_);
  }
}

void ContextPredictor::update(int bit) {
  if (bitHistory_) byBitHistory_.update(*bitHistory_, bit);
  if (confidence_) byConfidence_.update(*confidence_, bit);
  if (repeats_) byRepeats_.update(*repeats_, bit);
  if (!counter_) return;

  float p = static_cast<float>(counter_->p1) / 65536.0f;
  p += (static_cast<float>(bit) - p) / (static_cast<float>(counter_->count) + kRateOffset);
  counter_->p1 = static_cast<std::uint16_t>(std::clamp(p * 65536.0f, 16.0f, 65519.0f));
  if (counter_->count < kCountLimit) ++counter_->count;

  std::uint8_t& same = bit ? counter_->ones : counter_->zeros;
  std::uint8_t& other = bit ? counter_->zeros : counter_->ones;
  if (same < kFadedCounts - 1) ++same;
  if (other > 2) other = static_cast<std::uint8_t>((other + 3) / 2);
  counter_->lastTwo = static_cast<std::uint8_t>((counter_->lastTwo * 2 + bit) & 3);
}

void ContextPredictor::endByte(std::uint8_t byte) {
  if (!firstHalf_) return;
  if (firstHalf_->repeats > 0 && firstHalf_->lastByte == byte) {
    if (firstHalf_->repeats < 255) ++firstHalf_->repeats;
  } else {
    firstHalf_->lastByte = byte;
    firstHalf_->repeats = 1;
  }
}

}  // namespace silpack
