#include "core/model/context_predictor.h"

#include <algorithm>
#include <bit>
#include <new>
#include <stdexcept>

#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "core/array.h"
#include "core/fail.h"
#include "core/model/stretch_squash.h"

namespace silpack {
namespace {

// The nth update moves the probability by 1 / (n + offset).
constexpr float kRateOffset = 3.5f;
constexpr std::uint8_t kCountLimit = 255;

constexpr std::size_t kConfidenceLevels = 12;
constexpr int kLogOddsLevels = 33;
constexpr float kLogOddsSpacing = 0.6f;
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

  Array<State> states = {State{}};
  Array<std::array<std::uint8_t, 2>> next;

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
    if (result > 255) fail<std::logic_error>("too many bit histories");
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
    offsets[k] = static_cast<std::uint16_t>(confidenceLevel(static_cast<std::uint8_t>(k)) * kLogOddsLevels);
  return offsets;
}();

/// The nearest of kLogOddsLevels levels, by the top 12 bits of a counter's probability.
const Array<std::uint8_t> kLogOddsLevelOf = [] {
  Array<std::uint8_t> levels(1 << 12);
  constexpr float kCenter = kLogOddsLevels / 2;
  for (std::size_t i = 0; i < levels.size(); ++i) {
    const float x = stretch((static_cast<float>(i) + 0.5f) / 4096.0f) / kLogOddsSpacing;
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

/// A bit for each of the 16 numbers that is the wanted one, the first one in the lowest bit.
std::uint32_t findAll(const std::array<std::uint16_t, 16>& numbers, std::uint16_t wanted) {
#if defined(__SSE2__)
  const __m128i all = _mm_set1_epi16(static_cast<short>(wanted));
  const auto matches = [&](std::size_t at) {
    return _mm_cmpeq_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(&numbers[at])), all);
  };
  return static_cast<std::uint32_t>(_mm_movemask_epi8(_mm_packs_epi16(matches(0), matches(8))));
#elif defined(__ARM_NEON) && defined(__aarch64__)
  constexpr std::array<std::uint16_t, 8> kBits = {1, 2, 4, 8, 16, 32, 64, 128};
  const auto matches = [&](std::size_t at) {
    const uint16x8_t equal = vceqq_u16(vld1q_u16(&numbers[at]), vdupq_n_u16(wanted));
    return static_cast<std::uint32_t>(vaddvq_u16(vandq_u16(equal, vld1q_u16(kBits.data()))));
  };
  return matches(0) | matches(8) << 8;
#else
  std::uint32_t found = 0;
  for (std::size_t i = 0; i < 16; ++i) found |= std::uint32_t{numbers[i] == wanted} << i;
  return found;
#endif
}

/// Position of `partialByte` among the 15 counters of its half.
std::size_t counterIndex(std::uint32_t partialByte) {
  if (partialByte < 16) return partialByte - 1;
  const int bitsInHalf = std::bit_width(partialByte) - 5;
  return ((1u << bitsInHalf) | (partialByte & ((1u << bitsInHalf) - 1))) - 1;
}

}  // namespace

// A rarely seen context needs very little space. After just one observation
// its 15 counters have only 18 possible states: one per nibble, plus two for
// upper-case folding. Repeated contexts have a full set of counters, allocated
// on demand. A block is always read into an ordinary Slot for training.
struct ContextPredictor::SharedTable {
  struct Record {
    std::uint16_t owner;
    std::uint8_t lastByte, repeats;
    std::uint32_t code;

    std::uint32_t count() const { return code >> 24; }
    std::size_t index() const { return code & 0xFFFFFFu; }
  };
  static_assert(sizeof(Record) == 8);
  static constexpr std::size_t kPage = 4096;

  SharedTable(int bits, std::size_t choices)
      : tableBits(bits), ways(choices), table(makeZeroed<Record>(std::size_t{1} << bits)) {
    for (std::size_t code = 0; code < singletons.size(); ++code) {
      const bool folded = code >= 16;
      const auto nibble = folded ? code - 10 : code;
      std::size_t path = 1;
      for (int shift = 3; shift >= 0; --shift) {
        const auto bit = nibble >> shift & 1;
        // With case folding the last bit of 011x uses the counter for 010x.
        auto& c = singletons[code].counters[(folded && shift == 0 ? 10 : path) - 1];
        const float p = 0.5f + (static_cast<float>(bit) - 0.5f) * kRates[0];
        c = {static_cast<std::uint16_t>(p * 65536.0f), 1, kBitHistories.next[0][bit]};
        path = path * 2 + bit;
      }
    }
  }

  static std::uint32_t singleCode(const Slot& row) {
    const auto& c = row.counters;
    const auto bit = [&](std::uint32_t at) { return static_cast<std::uint32_t>(c[at].p1) >> 15; };
    const auto one = bit(0);
    const auto two = one * 2 + bit(1 + one);
    const auto three = two * 2 + bit(3 + two);
    return c[7 + three].count ? three * 2 + bit(7 + three) : 16 + bit(9);
  }

  bool lookup(Place place, Slot& result) const {
    for (std::size_t i = 0; i < ways; ++i) {
      const auto& item = table[place.index ^ i];
      if (item.owner != place.owner) continue;
      if (item.count() == 1) {
        result = singletons[item.index()];
        result.owner = item.owner;
        result.lastByte = item.lastByte;
        result.repeats = item.repeats;
      } else
        result = dense(item.index());
      return true;
    }
    return false;
  }

  void store(std::size_t index, const Slot& row) {
    auto* dest = &table[index];
    for (std::size_t i = 0; i < ways; ++i) {
      auto& item = table[index ^ i];
      if (item.owner == row.owner) {
        if (item.count() > row.counters[0].count) return;
        dest = &item;
        break;
      }
      if (item.count() < dest->count()) dest = &item;
    }
    const std::uint32_t count = row.counters[0].count;
    const auto old = static_cast<std::uint32_t>(dest->index());
    std::uint32_t id;
    if (count == 1) {
      if (dest->count() > 1) vacant.push_back(old);
      id = singleCode(row);
    } else {
      if (dest->count() > 1)
        id = old;
      else if (!vacant.empty()) {
        id = vacant.back();
        vacant.pop_back();
      } else {
        id = used++;
        if (id % kPage == 0) pages.push_back(std::make_unique<Slot[]>(kPage));
      }
      dense(id) = row;
    }
    *dest = {row.owner, row.lastByte, row.repeats, (count << 24) | id};
  }
  Slot& dense(std::size_t i) const { return pages[i / kPage][i % kPage]; }

  int tableBits;
  std::size_t ways;
  ZeroedArray<Record> table;
  std::array<Slot, 18> singletons{};
  Array<std::unique_ptr<Slot[]>> pages;
  Array<std::uint32_t> vacant;
  std::uint32_t used = 0;
  ZeroedArray<Slot> prefix_;  // what the predictor that made this one shared had learned before
};

std::shared_ptr<ContextPredictor::SharedTable> ContextPredictor::sharedTable(int bits, std::size_t ways) {
  // A record has 24 bits for its index into the pool of full slots.
  if (bits < 1 || bits > 24 || ways > (std::size_t{1} << bits) || !std::has_single_bit(ways))
    fail<std::invalid_argument>("invalid shared context table size");
  return std::make_shared<SharedTable>(bits, ways);
}

ContextPredictor::ContextPredictor(bool ignoresCase, int tableBits, std::size_t ways)
    : ignoresCase_(ignoresCase),
      tableBits_(tableBits),
      ways_(ways),
      memory_(makeZeroed<Slot>(std::size_t{1} << tableBits)),  // all zeros means unused
      table_(memory_.get()),
      directories_(ways > kFewWays ? makeZeroed<Directory>(((std::size_t{1} << tableBits) + 15) / 16)
                                   : nullptr),
      byBitHistory_(kBitHistories.states.size() * 256),
      byConfidence_(kConfidenceLevels * kLogOddsLevels),
      byRepeats_(kRepeatLevels * 8 * 2) {
  for (std::size_t i = 0; i < kBitHistories.states.size(); ++i) {
    const auto [zeros, ones, lastTwo] = kBitHistories.states[i];
    const auto z = static_cast<float>(zeros * zeros);
    const auto o = static_cast<float>(ones * ones);
    for (std::size_t bits = 0; bits < 256; ++bits) {
      byBitHistory_[bits * kBitHistories.states.size() + i] =
          AdaptiveBitProbability((o + 0.4f) / (z + o + 0.8f));
    }
  }
  for (std::size_t level = 0; level < kConfidenceLevels; ++level) {
    for (int i = 0; i < kLogOddsLevels; ++i) {
      byConfidence_[level * kLogOddsLevels + static_cast<std::size_t>(i)] =
          AdaptiveBitProbability(squash(static_cast<float>(i - kLogOddsLevels / 2) * kLogOddsSpacing));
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
  return {(key >> 40) & ((std::uint64_t{1} << (shared_ ? shared_->tableBits : tableBits_)) - 1),
          owner == 0 ? std::uint16_t{1} : owner};
}

void ContextPredictor::prefetch(Place place) const {
  if (shared_) {
    __builtin_prefetch(&block_[place.index & (kBlockSlots - 1)], 1);
    __builtin_prefetch(&shared_->table[place.index], 0);
    place.index &= (std::size_t{1} << tableBits_) - 1;
  } else if (directories_) {
    return __builtin_prefetch(&directories_[place.index / 16], 1);
  }
  constexpr std::size_t kSlotsPerLine = kCacheLine / sizeof(Slot);
  for (std::size_t i = 0; i < ways_; i += kSlotsPerLine) __builtin_prefetch(&table_[place.index ^ i], 1);
}

ContextPredictor::Slot& ContextPredictor::findSlot(Place place) {
  uses_ = nullptr;
  if (shared_) return findSharedSlot(place);
  if (directories_) return findInDirectory(place);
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

/// Makes the same choices as findSlot().
ContextPredictor::Slot& ContextPredictor::findInDirectory(Place place) {
  Directory& directory = directories_[place.index / 16];
  const std::size_t start = place.index % 16;
  std::size_t way = start;
  bool isNew = false;
  if (directory.owners[start] != place.owner) {
    const std::uint32_t reachable = ((1u << ways_) - 1) << (start & ~(ways_ - 1));
    const std::uint32_t found = findAll(directory.owners, place.owner) & reachable;
    if (found) {
      way = static_cast<std::size_t>(std::countr_zero(found));
    } else {
      isNew = true;
      for (std::size_t i = 1; i < ways_; ++i) {
        if (directory.uses[start ^ i] < directory.uses[way]) way = start ^ i;
      }
    }
  }
  Slot& slot = table_[place.index - start + way];
  uses_ = &directory.uses[way];
  if (isNew) {
    directory.owners[way] = place.owner;
    directory.uses[way] = 0;
    slot = Slot{};
    slot.owner = place.owner;
  } else {
    __builtin_prefetch(&slot, 1);
  }
  return slot;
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
  if (shared_->lookup(place, *victim)) return *victim;
  const std::size_t original = place.index & ((std::size_t{1} << tableBits_) - 1);
  for (std::size_t i = 0; i < ways_; ++i) {
    const Slot& other = table_[original ^ i];
    if (other.owner == place.owner) return *victim = other;
  }
  *victim = Slot{};
  victim->owner = place.owner;
  return *victim;
}

void ContextPredictor::continueFrom(const ContextPredictor& other) {
  // The same place in a copy of an array.
  const auto moved = [](auto* place, const auto* from, auto* to) {
    return place ? to + (place - from) : nullptr;
  };
  byBitHistory_ = other.byBitHistory_;
  byConfidence_ = other.byConfidence_;
  byRepeats_ = other.byRepeats_;
  bitHistory_ = moved(other.bitHistory_, other.byBitHistory_.data(), byBitHistory_.data());
  confidence_ = moved(other.confidence_, other.byConfidence_.data(), byConfidence_.data());
  repeats_ = moved(other.repeats_, other.byRepeats_.data(), byRepeats_.data());
  context_ = other.context_;
  next_ = other.next_;
  partialByte_ = other.partialByte_;

  shared_ = other.shared_;
  if (shared_) {
    memory_.reset();
    directories_.reset();
    uses_ = nullptr;
    table_ = other.table_;
    block_ = other.block_;
    updates_ = other.updates_;
    useSlots(other, other.block_.data(), block_.data());
    return;
  }
  // Only touch the memory of slots that are in use.
  const std::size_t slots = std::size_t{1} << tableBits_;
  for (std::size_t i = 0; i < slots; i += 16) {
    if (directories_) directories_[i / 16] = other.directories_[i / 16];
    for (std::size_t j = i; j < std::min(i + 16, slots); ++j) {
      if (directories_ ? directories_[i / 16].owners[j - i] : other.table_[j].owner)
        table_[j] = other.table_[j];
    }
  }
  if (directories_) uses_ = moved(other.uses_, &other.directories_[0].uses[0], &directories_[0].uses[0]);
  useSlots(other, other.table_, table_);
}

void ContextPredictor::useSlots(const ContextPredictor& other, const Slot* from, Slot* to) {
  const Slot* const slot = other.slot_;
  const Counter* const counter = other.counter_;
  firstHalf_ = slot_ = slot ? to + (slot - from) : nullptr;
  counter_ = counter ? slot_->counters.data() + (counter - slot->counters.data()) : nullptr;
}

void ContextPredictor::share(std::shared_ptr<SharedTable> table) {
  shared_ = std::move(table);
  shared_->prefix_ = std::move(memory_);
  directories_.reset();
  uses_ = nullptr;
  block_.resize(kBlockSlots);
  if (!slot_) return;
  // From now on, everyone only reads the table. So the slot in use has to move.
  next_ = locate(*context_);
  const std::size_t index = next_.index & (kBlockSlots - 1);
  block_[index] = *slot_;
  updates_.push_back(
      {static_cast<std::uint32_t>(next_.index), static_cast<std::uint32_t>(index), next_.owner});
  useSlots(*this, slot_, &block_[index]);
}

void ContextPredictor::publish() {
  if (!shared_) return;
  for (std::size_t i = 0; i < updates_.size(); ++i) {
    if (i + 32 < updates_.size()) {
      const auto& ahead = updates_[i + 32];
      __builtin_prefetch(&shared_->table[ahead.index], 1);
      __builtin_prefetch(&block_[ahead.slot], 1);
    }
    const auto& item = updates_[i];
    Slot& row = block_[item.slot];
    if (row.owner != item.owner) continue;
    if (row.counters[0].count) shared_->store(item.index, row);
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

void ContextPredictor::prepareLogOdds(std::span<ContextPredictor> predictors, std::uint32_t partialByte,
                                      float* trust, float* inputs) {
  constexpr std::size_t kAhead = 8;
  const std::size_t count = predictors.size();
  if (partialByte >= 16 && partialByte < 32) {
    for (ContextPredictor& predictor : predictors) predictor.beginSecondHalf();
  }
  for (std::size_t i = 0; i < std::min(kAhead, count); ++i) predictors[i].findCounter(partialByte);
  for (std::size_t i = 0; i < count; ++i) {
    if (i + kAhead < count) predictors[i + kAhead].findCounter(partialByte);
    float* const next = inputs + i * kInputs;
    trust[i] = predictors[i].judge(partialByte, next);
    // Zero trust means no bit history. All four probabilities are 0.5, with log-odds +0.
    if (trust[i] == 0.0f)
      std::fill_n(next, kInputs, 0.0f);
    else
      stretchInPlace({next, kInputs});
  }
}

void ContextPredictor::findCounter(std::uint32_t partialByte) {
  counter_ = nullptr;
  bitHistory_ = nullptr;
  if (!context_) return;
  const std::uint32_t bits =
      partialByte >= 8 && partialByte < 16 ? foldCase(partialByte, 1, 0b1010) : partialByte;
  counter_ = &slot_->counters[counterIndex(bits)];
  if (counter_->count == 0) return;  // then the whole byte has not followed before
  bitHistory_ = &byBitHistory_[partialByte * kBitHistories.states.size() + counter_->bitHistory];
  __builtin_prefetch(bitHistory_, 1);
}

float ContextPredictor::judge(std::uint32_t partialByte, float* probabilities) {
  constexpr float kNoIdea = 0.5f;
  probabilities[0] = probabilities[1] = probabilities[2] = probabilities[3] = kNoIdea;
  confidence_ = repeats_ = nullptr;
  if (!bitHistory_) return 0.0f;

  probabilities[0] = static_cast<float>(counter_->p1) * (1.0f / 65536.0f);
  probabilities[1] = bitHistory_->p1();
  confidence_ = &byConfidence_[kConfidenceOffset[counter_->count] + kLogOddsLevelOf[counter_->p1 >> 4]];
  probabilities[2] = confidence_->p1();

  const int bitsSeen = std::bit_width(partialByte) - 1;
  const std::uint32_t last = firstHalf_->lastByte | 0x100u;
  if (last >> (8 - bitsSeen) == partialByte) {
    const std::size_t expectedBit = (last >> (7 - bitsSeen)) & 1u;
    const std::size_t times = std::min<std::size_t>(firstHalf_->repeats, kRepeatLevels - 1);
    repeats_ = &byRepeats_[(times * 8 + static_cast<std::size_t>(bitsSeen)) * 2 + expectedBit];
    probabilities[3] = repeats_->p1();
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
  if (uses_ && counter_ == slot_->counters.data()) *uses_ = counter_->count;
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

void ContextPredictor::prepareInputs(std::span<ContextPredictor> predictors, Range some,
                                     std::uint32_t partialByte, float* inputs) {
  constexpr std::size_t kMost = 256;
  const std::size_t count = some.end - some.begin;
  if (count > kMost) {
    prepareInputs(predictors, {some.begin, some.begin + kMost}, partialByte, inputs);
    return prepareInputs(predictors, {some.begin + kMost, some.end}, partialByte, inputs);
  }
  std::array<float, kMost> trust;
  inputs += some.begin * kInputs;
  prepareLogOdds(predictors.subspan(some.begin, count), partialByte, trust.data(), inputs);
  // Keep the four log-odds together above, then scale the first of each group.
  for (std::size_t i = 0; i < count; ++i) inputs[i * kInputs] *= trust[i];
}

}  // namespace silpack
