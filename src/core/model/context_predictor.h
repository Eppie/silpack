#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>

#include "core/model/adaptive_map.h"

namespace silpack {

// Predicts each bit from what followed the same context before.
//
// A hash table maps each context to its statistics, in slots that cover half a byte: one
// counter for each of the 15 combinations of bits that can come before a bit in that
// half. A slot remembers who owns it, so contexts never read each other's statistics.
class ContextPredictor {
 public:
  static constexpr std::size_t kInputs = 4;

  static constexpr int kDefaultTableBits = 20;

  /// There is room for 2^tableBits half bytes.
  explicit ContextPredictor(bool ignoresCase = false, int tableBits = kDefaultTableBits);

  /// Starts a new byte. No context means no opinion.
  void beginByte(std::optional<std::uint64_t> context);

  /// Whether this byte's context has occurred before.
  bool seenBefore() const { return firstHalf_ && firstHalf_->counters[0].count > 0; }

  /// Writes kInputs mixer inputs for the next bit. `partialByte` holds the bits of the
  /// byte so far after a leading 1.
  void predict(std::uint32_t partialByte, float* inputs);
  void update(int bit);

  /// Call after the last bit of each byte.
  void endByte(std::uint8_t byte);

 private:
  struct Counter {
    std::uint16_t p1 = 1 << 15;  // scaled by 2^16
    std::uint8_t count = 0;
    std::uint8_t zeros = 0;  // recent zeros and ones, up to 15; each fades when the other occurs
    std::uint8_t ones = 0;
    std::uint8_t lastTwo = 1;  // the last two bits
  };

  struct Slot {
    std::uint32_t owner = 0;
    std::uint8_t lastByte = 0;  // what followed last time
    std::uint8_t repeats = 0;   // how many times in a row; 0 means never seen
    std::array<Counter, 15> counters;
  };

  Slot& findSlot(std::uint64_t key);

  bool ignoresCase_;
  int tableBits_;
  struct Free {
    void operator()(Slot* slots) const { std::free(slots); }
  };
  std::unique_ptr<Slot[], Free> table_;
  std::optional<std::uint64_t> context_;
  Slot* firstHalf_ = nullptr;
  Slot* slot_ = nullptr;
  Counter* counter_ = nullptr;

  // What each kind of evidence turned out to be worth.
  AdaptiveMap byBitHistory_;
  AdaptiveMap byConfidence_;
  AdaptiveMap byRepeats_;
  std::optional<std::size_t> bitHistory_;
  std::optional<std::size_t> confidence_;
  std::optional<std::size_t> repeats_;
};

}  // namespace silpack
