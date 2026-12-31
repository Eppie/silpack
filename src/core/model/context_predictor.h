#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/model/adaptive_bit_probability.h"
#include "core/team.h"

namespace silpack {

// Predicts each bit from what followed the same context before.
//
// A hash table maps each context to its statistics, in slots that cover half a byte: one
// counter for each of the 15 combinations of bits that can come before a bit in that
// half. A slot remembers who owns it, so contexts never read each other's statistics.
class alignas(kCacheLine) ContextPredictor {
 public:
  static constexpr std::size_t kInputs = 4;

  /// There is room for 2^tableBits half bytes. Each may go in any of `ways` neighboring slots,
  /// which is a power of 2.
  ContextPredictor(bool ignoresCase, int tableBits, std::size_t ways = 2);

  // Exchange sparse observations between parallel parts of a file. During one
  // block every worker reads the shared history and trains its own table. Only
  // between blocks are the new observations published, in a fixed order.
  struct SharedTable;
  static std::shared_ptr<SharedTable> sharedTable(int bits, std::size_t ways = 2);
  /// At the start of a byte: moves what this one has learned to a new shared table. Predictors that
  /// continue from this one then use the same.
  void share(std::shared_ptr<SharedTable> table);
  int tableBits() const { return tableBits_; }
  void publish();
  /// Goes on where a predictor of the same size is now, at the start of a byte.
  void continueFrom(const ContextPredictor& other);

  /// Sets the context of the next byte, and asks for the memory that it needs. Doing this for
  /// all predictors before beginning the byte lets the slow memory accesses overlap. No
  /// context means no opinion.
  void setContext(std::optional<std::uint64_t> context);
  void beginByte();

  /// Whether this byte's context has occurred before.
  bool seenBefore() const { return firstHalf_ && firstHalf_->counters[0].count > 0; }

  /// Writes kInputs probabilities for the next bit. As logits, they are inputs for a mixer,
  /// after multiplying the first one by the number that this returns: how far to trust it.
  /// `partialByte` holds the bits of the byte so far after a leading 1.
  float predict(std::uint32_t partialByte, float* probabilities) {
    if (partialByte >= 16 && partialByte < 32) beginSecondHalf();
    findCounter(partialByte);
    return judge(partialByte, probabilities);
  }
  /// The same for several, each of which writes its result to `trust`. This is faster, since
  /// it asks for the memory that the next few need.
  static void predictAll(std::span<ContextPredictor> predictors, std::uint32_t partialByte, float* trust,
                         float* probabilities);
  /// The same for some of the predictors, turned into inputs for a mixer. Different threads can do
  /// different ones. `inputs` are those of all predictors.
  static void prepareInputs(std::span<ContextPredictor> predictors, Range some, std::uint32_t partialByte,
                            float* inputs);
  /// A share of so many predictors. Its inputs fill whole cache lines, so that threads do not get in
  /// each other's way.
  static Range shareOfAll(std::size_t predictors, std::size_t share, std::size_t shares) {
    return shareOf(predictors, share, shares, kCacheLine / sizeof(float) / kInputs);
  }
  /// Very roughly how many nanoseconds one of them needs for a bit.
  static constexpr std::size_t kBitTime = 45;
  void update(int bit);

  /// Call after the last bit of each byte.
  void endByte(std::uint8_t byte);

 private:
  struct Counter {
    std::uint16_t p1 = 1 << 15;  // scaled by 2^16
    std::uint8_t count = 0;
    std::uint8_t bitHistory = 0;  // a number that stands for the recent bits
  };

  // Fills a cache line of 64 bytes, or half of one of 128.
  struct alignas(64) Slot {
    std::uint16_t owner = 0;
    std::uint8_t lastByte = 0;  // what followed last time
    std::uint8_t repeats = 0;   // how many times in a row; 0 means never seen
    std::array<Counter, 15> counters;
  };

  // Who owns 16 neighboring slots, and how often each was used: the count of its first counter. With
  // many ways, looking here first saves loading the slots that belong to other contexts.
  struct alignas(64) Directory {
    std::array<std::uint16_t, 16> owners;
    std::array<std::uint8_t, 16> uses;
  };
  static constexpr std::size_t kFewWays = 2;

  // Where to look for the statistics of a context.
  struct Place {
    std::size_t index = 0;
    std::uint16_t owner = 0;
  };
  Place locate(std::uint64_t key) const;
  Slot& findSlot(Place place);
  Slot& findInDirectory(Place place);
  /// Finds the slot for the second half of the byte, once its first half is known.
  void beginSecondHalf() {
    if (context_) slot_ = &findSlot(next_);
  }
  Slot& findSharedSlot(Place place);
  /// At the start of a byte: uses the same slot and counter as another predictor, in a copy of the
  /// array that they are in.
  void useSlots(const ContextPredictor& other, const Slot* from, Slot* to);
  /// Asks for the memory that findSlot() needs.
  void prefetch(Place place) const;

  /// The two parts of predict().
  void findCounter(std::uint32_t partialByte);
  float judge(std::uint32_t partialByte, float* probabilities);

  /// The bits so far, with a small letter turned into a capital one if case does not matter.
  std::uint32_t foldCase(std::uint32_t bits, std::uint32_t caseBit, std::uint32_t letterBit) const;

  bool ignoresCase_;
  int tableBits_;
  std::size_t ways_;
  ZeroedArray<Slot> memory_;
  Slot* table_;
  ZeroedArray<Directory> directories_;  // for more than a few ways
  std::uint8_t* uses_ = nullptr;        // of the slot in use, if it is in a directory
  struct Note {
    std::uint32_t index;
    std::uint32_t slot;
    std::uint16_t owner;
  };
  std::shared_ptr<SharedTable> shared_;
  std::vector<Note> updates_;
  static constexpr std::size_t kBlockSlots = 32768;
  AlignedVector<Slot> block_;
  std::optional<std::uint64_t> context_;
  Place next_;                     // of the half byte that comes next
  std::uint32_t partialByte_ = 1;  // the bits so far, after a leading 1
  Slot* firstHalf_ = nullptr;
  Slot* slot_ = nullptr;
  Counter* counter_ = nullptr;

  // What each kind of evidence turned out to be worth, and which of it is in use.
  AlignedVector<AdaptiveBitProbability> byBitHistory_;  // one set for each combination of bits so far
  std::vector<AdaptiveBitProbability> byConfidence_;
  std::vector<AdaptiveBitProbability> byRepeats_;
  AdaptiveBitProbability* bitHistory_ = nullptr;
  AdaptiveBitProbability* confidence_ = nullptr;
  AdaptiveBitProbability* repeats_ = nullptr;
};

}  // namespace silpack
