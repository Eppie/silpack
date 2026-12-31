#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/model/float32x16.h"
#include "core/team.h"

namespace silpack {

// Learns how much to add to the log-odds of a forecast. Each clue about the current symbol has a say
// of its own after every prefix of its bits. All of them are trained together, so a clue that
// tells nothing new receives little weight.
class LogOddsCorrection {
 public:
  /// Each group of clues gets a table with 2^tableBits offsets.
  LogOddsCorrection(int tableBits, float rate) : tableBits_(tableBits), rate_(rate) {}

  /// Starts a symbol. The number of clues can vary.
  void begin(std::span<const std::uint64_t> clues);

  /// Different threads can do different groups, since each has its own table.
  std::size_t groups() const { return groups_; }
  /// Roughly how many nanoseconds it takes to train a group and look up its next offsets.
  static constexpr std::size_t kGroupTime = 100;
  /// `partial` holds the bits so far after a leading 1.
  void lookUp(Range groups, std::uint32_t partial);
  /// Trains what the last lookUp() found. `error` is how much the chance of a 1 was too low.
  void train(Range groups, float error);

  /// Of the offsets that were looked up.
  float sum() const;

 private:
  static constexpr std::size_t kSize = Float32x16::kSize;

  struct Offset {
    float value;
    float squares;  // the sum of the squared errors
  };
  struct alignas(128) Group {
    std::array<float, kSize> values;
    std::array<float, kSize> squares;
    std::array<Offset*, kSize> found;
    std::array<std::uint64_t, kSize> clues;
    std::size_t count;
    float sum;
    ZeroedArray<Offset> table;
  };

  int tableBits_;
  float rate_;
  std::size_t groups_ = 0;
  std::vector<Group> all_;
};

}  // namespace silpack
