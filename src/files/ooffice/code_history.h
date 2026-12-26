#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/symbols/field_model.h"
#include "files/ooffice/machine.h"

namespace silpack::ooffice {

// The instructions so far, and earlier places where the same ones occurred in a row. What
// followed there is a good guess for what comes next.
class CodeHistory {
 public:
  /// Three from short to long that are exact, and three where the instructions may use other
  /// registers and numbers, as long as the registers have the same roles.
  static constexpr std::size_t kMatches = 6;
  static constexpr std::size_t kExactMatches = 3;

  CodeHistory();

  void add(const CodeInstruction& x);

  /// A finished instruction: 1 is the latest. Blank before the start.
  const CodeInstruction& last(std::size_t age) const { return instructions_[instructions_.size() - age]; }
  std::size_t size() const { return instructions_.size(); }

  /// The instruction that a match expects next, or null.
  const CodeInstruction* expected(std::size_t match) const {
    return matches_[match].position > 0 ? &instructions_[matches_[match].position] : nullptr;
  }
  /// How far to trust the match, for a FieldModel::Guess.
  std::uint32_t situation(std::size_t match) const;
  /// The longest match there is, as a number below kLengthLevels.
  std::size_t lengthLevel() const { return lengthLevel(0); }
  /// The same for the matches that are not exact.
  std::size_t looseLengthLevel() const { return lengthLevel(kExactMatches); }
  static constexpr std::size_t kLengthLevels = 97;

 private:
  static constexpr std::size_t kBlanks = 32;

  struct Match {
    std::size_t minLength = 0;
    std::uint64_t CodeInstruction::* key = nullptr;  // what has to be the same
    std::vector<std::uint32_t> lastSeen;  // by hash of minLength instructions: the position after them
    std::size_t position = 0;             // of the expected instruction; 0 means no match
    int length = 0;
    int misses = 0;
  };
  void update(Match& match);
  std::size_t lengthLevel(std::size_t firstMatch) const;

  std::vector<CodeInstruction> instructions_;
  std::array<Match, kMatches> matches_;
};

}  // namespace silpack::ooffice
