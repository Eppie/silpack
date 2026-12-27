#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

#include "core/model/learned_chance.h"

namespace silpack {

// Predicts each bit from what followed the same context before.
//
// A hash table maps each context to its statistics, in slots that cover half a byte: one
// counter for each of the 15 combinations of bits that can come before a bit in that
// half. A slot remembers who owns it, so contexts never read each other's statistics.
class ContextPredictor {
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
  void share(std::shared_ptr<SharedTable> previous) {
    shared_ = std::move(previous);
    block_.resize(kBlockSlots);
  }
  int tableBits() const { return tableBits_; }
  void publish();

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
  float predict(std::uint32_t partialByte, float* chances);
  void update(int bit);

  /// Call after the last bit of each byte.
  void endByte(std::uint8_t byte);

 private:
  struct Counter {
    std::uint16_t p1 = 1 << 15;  // scaled by 2^16
    std::uint8_t count = 0;
    std::uint8_t bitHistory = 0;  // a number that stands for the recent bits
  };

  // Two slots fill a cache line of 128 bytes, or one fills a line of 64.
  struct alignas(64) Slot {
    std::uint16_t owner = 0;
    std::uint8_t lastByte = 0;  // what followed last time
    std::uint8_t repeats = 0;   // how many times in a row; 0 means never seen
    std::array<Counter, 15> counters;
  };

  // Where to look for the statistics of a context.
  struct Place {
    std::size_t index = 0;
    std::uint16_t owner = 0;
  };
  Place locate(std::uint64_t key) const;
  Slot& findSlot(Place place);
  Slot& findSharedSlot(Place place);
  /// Asks for the memory of the slots that `place` may use.
  void prefetch(Place place) const;

  /// The bits so far, with a small letter turned into a capital one if case does not matter.
  std::uint32_t foldCase(std::uint32_t bits, std::uint32_t caseBit, std::uint32_t letterBit) const;

  bool ignoresCase_;
  int tableBits_;
  std::size_t ways_;
  struct Free {
    void operator()(void* memory) const { std::free(memory); }
  };
  std::unique_ptr<void, Free> memory_;
  Slot* table_;
  struct Note {
    std::uint32_t index;
    std::uint32_t slot;
    std::uint16_t owner;
  };
  std::shared_ptr<SharedTable> shared_;
  std::vector<Note> updates_;
  static constexpr std::size_t kBlockSlots = 32768;
  std::vector<Slot> block_;
  std::optional<std::uint64_t> context_;
  Place next_;                     // of the half byte that comes next
  std::uint32_t partialByte_ = 1;  // the bits so far, after a leading 1
  Slot* firstHalf_ = nullptr;
  Slot* slot_ = nullptr;
  Counter* counter_ = nullptr;

  // What each kind of evidence turned out to be worth, and which of it is in use.
  std::vector<LearnedChance> byBitHistory_;  // one set for each combination of bits so far
  std::vector<LearnedChance> byConfidence_;
  std::vector<LearnedChance> byRepeats_;
  LearnedChance* bitHistory_ = nullptr;
  LearnedChance* confidence_ = nullptr;
  LearnedChance* repeats_ = nullptr;
};

}  // namespace silpack
