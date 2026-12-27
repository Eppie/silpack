#include "core/model/context_predictor.h"

#include <algorithm>
#include <bit>
#include <new>
#include <stdexcept>
#include <vector>

#include "core/model/logistic.h"

namespace silpack {
namespace {

// The nth update moves the probability by 1 / (n + offset).
constexpr float kRateOffset = 3.5f;
constexpr std::uint8_t kCountLimit = 255;

constexpr std::size_t kConfidenceLevels = 12;
constexpr int kLogitLevels = 33;
constexpr float kLogitSpacing = 0.6f;
constexpr std::size_t kRepeatLevels = 32;

// The recent bits of a context: how many zeros and ones, up to 14, and the last two. Each
// count fades when the other bit occurs, so only some combinations are possible. They
// are numbered, starting with the empty one, and the numbers fit in a byte.
struct BitHistories {
  struct State {
    std::uint8_t zeros = 0;
    std::uint8_t ones = 0;
    std::uint8_t lastTwo = 1;
    bool operator==(const State&) const = default;
  };

  std::vector<State> states = {State{}};
  std::vector<std::array<std::uint8_t, 2>> next;

  BitHistories() {
    for (std::size_t i = 0; i < states.size(); ++i) {
      next.push_back({number(after(states[i], 0)), number(after(states[i], 1))});
    }
  }

 private:
  static State after(State state, int bit) {
    constexpr std::uint8_t kMax = 14;
    std::uint8_t& same = bit ? state.ones : state.zeros;
    std::uint8_t& other = bit ? state.zeros : state.ones;
    if (same < kMax) ++same;
    if (other > 2) other = static_cast<std::uint8_t>((other + 3) / 2);
    state.lastTwo = static_cast<std::uint8_t>((state.lastTwo * 2 + bit) & 3);
    return state;
  }

  std::uint8_t number(State state) {
    const auto found = std::find(states.begin(), states.end(), state);
    const auto result = found - states.begin();
    if (found == states.end()) states.push_back(state);
    if (result > 255) throw std::logic_error("too many bit histories");
    return static_cast<std::uint8_t>(result);
  }
};
const BitHistories kBitHistories;

constexpr std::size_t confidenceLevel(std::uint8_t count) {
  if (count <= 4) return count < 2 ? 0 : count - 1u;
  if (count <= 5) return 4;
  if (count <= 7) return 5;
  if (count <= 11) return 6;
  if (count <= 19) return 7;
  if (count <= 31) return 8;
  if (count < 100) return 9;
  return count < 250 ? 10 : 11;
}

constexpr auto kConfidenceOffset = [] {
  std::array<std::uint16_t, 256> offsets{};
  for (std::size_t k = 0; k < offsets.size(); ++k)
    offsets[k] = static_cast<std::uint16_t>(confidenceLevel(static_cast<std::uint8_t>(k)) * kLogitLevels);
  return offsets;
}();

/// The nearest of kLogitLevels levels, by the top 12 bits of a counter's probability.
const std::vector<std::uint8_t> kLogitLevelOf = [] {
  std::vector<std::uint8_t> levels(1 << 12);
  constexpr float kCenter = kLogitLevels / 2;
  for (std::size_t i = 0; i < levels.size(); ++i) {
    const float x = logit((static_cast<float>(i) + 0.5f) / 4096.0f) / kLogitSpacing;
    levels[i] = static_cast<std::uint8_t>(std::clamp(x + kCenter + 0.5f, 0.0f, 2 * kCenter));
  }
  return levels;
}();

/// By how often a context has occurred: how far to trust its counter, and the rate at which
/// the counter learns.
const std::array<float, 256> kTrust = [] {
  std::array<float, 256> trust{};
  for (std::size_t n = 0; n < 256; ++n)
    trust[n] = (static_cast<float>(n) + 0.5f) / (static_cast<float>(n) + 1.5f);
  return trust;
}();
const std::array<float, 256> kRates = [] {
  std::array<float, 256> rates{};
  for (std::size_t n = 0; n < 256; ++n) rates[n] = 1.0f / (static_cast<float>(n) + kRateOffset);
  return rates;
}();

/// Position of `partialByte` among the 15 counters of its half.
std::size_t counterIndex(std::uint32_t partialByte) {
  if (partialByte < 16) return partialByte - 1;
  const int bitsInHalf = std::bit_width(partialByte) - 5;
  return ((1u << bitsInHalf) | (partialByte & ((1u << bitsInHalf) - 1))) - 1;
}

}  // namespace

ContextPredictor::ContextPredictor(bool ignoresCase, int tableBits, std::size_t ways)
    : ignoresCase_(ignoresCase),
      tableBits_(tableBits),
      ways_(ways),
      // All zeros means unused. The system only provides memory for the parts that get used.
      memory_(std::calloc((std::size_t{1} << tableBits) + 1, sizeof(Slot))),
      byBitHistory_(kBitHistories.states.size() * 256),
      byConfidence_(kConfidenceLevels * kLogitLevels),
      byRepeats_(kRepeatLevels * 8 * 2) {
  if (!memory_) throw std::bad_alloc();
  const auto address = reinterpret_cast<std::uintptr_t>(memory_.get());
  table_ = reinterpret_cast<Slot*>((address + alignof(Slot) - 1) / alignof(Slot) * alignof(Slot));
  for (std::size_t i = 0; i < kBitHistories.states.size(); ++i) {
    const auto [zeros, ones, lastTwo] = kBitHistories.states[i];
    const auto z = static_cast<float>(zeros * zeros);
    const auto o = static_cast<float>(ones * ones);
    for (std::size_t bits = 0; bits < 256; ++bits) {
      byBitHistory_[bits * kBitHistories.states.size() + i] = LearnedChance((o + 0.4f) / (z + o + 0.8f));
    }
  }
  for (std::size_t level = 0; level < kConfidenceLevels; ++level) {
    for (int i = 0; i < kLogitLevels; ++i) {
      byConfidence_[level * kLogitLevels + static_cast<std::size_t>(i)] =
          LearnedChance(logistic(static_cast<float>(i - kLogitLevels / 2) * kLogitSpacing));
    }
  }
}

void ContextPredictor::setContext(std::optional<std::uint64_t> context) {
  context_ = context;
  if (!context) return;
  next_ = locate(*context);
  prefetch(next_);
}

void ContextPredictor::beginByte() {
  firstHalf_ = slot_ = context_ ? &findSlot(next_) : nullptr;
  partialByte_ = 1;
}

ContextPredictor::Place ContextPredictor::locate(std::uint64_t key) const {
  key *= 0x9E3779B97F4A7C15;
  key ^= key >> 31;
  key *= 0xD6E8FEB86659FD93;
  const auto owner = static_cast<std::uint16_t>(key);
  return {(key >> 40) & ((std::uint64_t{1} << (shared_ ? shared_->tableBits_ : tableBits_)) - 1),
          owner == 0 ? std::uint16_t{1} : owner};
}

void ContextPredictor::prefetch(Place place) const {
  if (shared_) {
    __builtin_prefetch(&block_[place.index & (kBlockSlots - 1)], 1);
    __builtin_prefetch(&shared_->table_[place.index], 0);
    __builtin_prefetch(&shared_->table_[place.index ^ 2], 0);
    place.index &= (std::size_t{1} << tableBits_) - 1;
  }
  // Two slots share a cache line of 128 bytes.
  for (std::size_t i = 0; i < ways_; i += 2) __builtin_prefetch(&table_[place.index ^ i], 1);
}

ContextPredictor::Slot& ContextPredictor::findSlot(Place place) {
  if (shared_) return findSharedSlot(place);
  Slot* victim = &table_[place.index];
  if (victim->owner == place.owner) return *victim;
  for (std::size_t i = 1; i < ways_; ++i) {
    Slot& slot = table_[place.index ^ i];
    if (slot.owner == place.owner) return slot;
    // Otherwise, take over whichever was used least. The first one wins a tie.
    if (slot.counters[0].count < victim->counters[0].count) victim = &slot;
  }
  *victim = Slot{};
  victim->owner = place.owner;
  return *victim;
}

ContextPredictor::Slot& ContextPredictor::findSharedSlot(Place place) {
  // Entries are private only until the block ends. Look in the shared table first
  // on each new visit, falling back to the table that learned the common prefix.
  const std::size_t index = place.index & (kBlockSlots - 1);
  Slot* victim = &block_[index];
  for (std::size_t i = 0; i < 4; ++i) {
    Slot& slot = block_[index ^ i];
    if (slot.owner == place.owner) return slot;
    if (!slot.owner) {
      victim = &slot;
      break;
    }
    if (slot.counters[0].count < victim->counters[0].count) victim = &slot;
  }
  updates_.push_back({static_cast<std::uint32_t>(place.index),
                      static_cast<std::uint32_t>(victim - block_.data()), place.owner});
  for (std::size_t i = 0; i < shared_->ways_; ++i) {
    const Slot& other = shared_->table_[place.index ^ i];
    if (other.owner == place.owner) return *victim = other;
  }
  const std::size_t original = place.index & ((std::size_t{1} << tableBits_) - 1);
  for (std::size_t i = 0; i < ways_; ++i) {
    const Slot& other = table_[original ^ i];
    if (other.owner == place.owner) return *victim = other;
  }
  *victim = Slot{};
  victim->owner = place.owner;
  return *victim;
}

void ContextPredictor::publish() {
  if (!shared_) return;
  // The prediction for the first byte after the split was already in progress when
  // the workers split. Once it is finished, keep only one copy of the prefix table.
  if (memory_) {
    if (!shared_->prefix_) {
      shared_->prefixMemory_ = std::move(memory_);
      shared_->prefix_ = table_;
    } else {
      memory_.reset();
      table_ = shared_->prefix_;
    }
  }
  for (std::size_t i = 0; i < updates_.size(); ++i) {
    if (i + 32 < updates_.size()) {
      const auto& ahead = updates_[i + 32];
      shared_->prefetch({ahead.index, ahead.owner});
      __builtin_prefetch(&block_[ahead.slot], 1);
    }
    const auto& item = updates_[i];
    Slot& row = block_[item.slot];
    if (row.owner != item.owner) continue;
    if (row.counters[0].count) {
      auto& dest = shared_->findSlot({item.index, item.owner});
      if (dest.counters[0].count <= row.counters[0].count) dest = row;
    }
    if (&row != firstHalf_) row.owner = 0;
  }
  updates_.clear();
  // beginByte() has already opened the first slot of the next block.
  if (firstHalf_)
    updates_.push_back({static_cast<std::uint32_t>(next_.index),
                        static_cast<std::uint32_t>(firstHalf_ - block_.data()), next_.owner});
}

// Upper and lower case letters differ in one bit, 0x20. To ignore case, let both share
// their statistics from there on.
std::uint32_t ContextPredictor::foldCase(std::uint32_t bits, std::uint32_t caseBit,
                                         std::uint32_t letterBit) const {
  return ignoresCase_ && (bits & ~(caseBit | (caseBit - 1))) == letterBit ? bits & ~caseBit : bits;
}

float ContextPredictor::predict(std::uint32_t partialByte, float* chances) {
  constexpr float kNoIdea = 0.5f;
  chances[0] = chances[1] = chances[2] = chances[3] = kNoIdea;
  counter_ = nullptr;
  bitHistory_ = confidence_ = repeats_ = nullptr;
  if (!context_) return 0.0f;

  if (partialByte >= 16 && partialByte < 32) slot_ = &findSlot(next_);
  const std::uint32_t bits =
      partialByte >= 8 && partialByte < 16 ? foldCase(partialByte, 1, 0b1010) : partialByte;
  counter_ = &slot_->counters[counterIndex(bits)];
  if (counter_->count == 0) return 0.0f;  // then the whole byte has not followed before

  chances[0] = static_cast<float>(counter_->p1) * (1.0f / 65536.0f);
  bitHistory_ = &byBitHistory_[partialByte * kBitHistories.states.size() + counter_->bitHistory];
  chances[1] = bitHistory_->p1();
  confidence_ =
      &byConfidence_[kConfidenceOffset[counter_->count] + kLogitLevelOf[counter_->p1 >> 4]];
  chances[2] = confidence_->p1();

  const int bitsSeen = std::bit_width(partialByte) - 1;
  const std::uint32_t last = firstHalf_->lastByte | 0x100u;
  if (last >> (8 - bitsSeen) == partialByte) {
    const std::size_t expectedBit = (last >> (7 - bitsSeen)) & 1u;
    const std::size_t times = std::min<std::size_t>(firstHalf_->repeats, kRepeatLevels - 1);
    repeats_ = &byRepeats_[(times * 8 + static_cast<std::size_t>(bitsSeen)) * 2 + expectedBit];
    chances[3] = repeats_->p1();
  }
  return kTrust[counter_->count];
}

void ContextPredictor::update(int bit) {
  partialByte_ = partialByte_ << 1 | static_cast<std::uint32_t>(bit);
  if (!counter_) return;
  if (bitHistory_) {
    bitHistory_->update(bit);
    confidence_->update(bit);
  }
  if (repeats_) repeats_->update(bit);

  float p = static_cast<float>(counter_->p1) * (1.0f / 65536.0f);
  p += (static_cast<float>(bit) - p) * kRates[counter_->count];
  counter_->p1 = static_cast<std::uint16_t>(std::clamp(p * 65536.0f, 16.0f, 65519.0f));
  counter_->count += counter_->count != kCountLimit;
  counter_->bitHistory = kBitHistories.next[counter_->bitHistory][static_cast<std::size_t>(bit)];

  if (partialByte_ >= 16 && partialByte_ < 32) {
    next_ = locate(*context_ + foldCase(partialByte_, 2, 0b10100) * 0x9E3779B97F4A7C15);
    prefetch(next_);
  }
}

void ContextPredictor::endByte(std::uint8_t byte) {
  if (!firstHalf_) return;
  if (firstHalf_->repeats > 0 && firstHalf_->lastByte == byte) {
    firstHalf_->repeats += firstHalf_->repeats != 255;
  } else {
    firstHalf_->lastByte = byte;
    firstHalf_->repeats = 1;
  }
}

}  // namespace silpack
