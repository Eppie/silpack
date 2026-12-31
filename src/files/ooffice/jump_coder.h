#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/symbols/candidate_scorer.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"
#include "files/ooffice/x86_instruction_state.h"

namespace silpack::ooffice {

// Codes where jumps within a function go. Many go where an earlier one went.
class JumpCoder {
 public:
  JumpCoder(FieldCoder& coder, const X86InstructionState& state);

  /// The distance from the end of the instruction, of 1 or 4 bytes. `next` is where that is.
  std::int32_t codeDistance(std::int32_t distance, int size, std::uint32_t next);

 private:
  using Guess = FieldModel::Guess;

  static constexpr std::size_t kFeatures = 10;
  static constexpr std::size_t kNearest = 5;

  void describeTargets(int size, std::uint32_t next);
  std::int32_t codeShort(std::int32_t distance);
  std::int32_t codeLong(std::int32_t distance);
  /// Finds the labels that are the most obvious targets.
  void findNearest(std::uint32_t next);
  std::uint64_t whatWasTested() const;

  FieldCoder& coder_;
  const X86InstructionState& state_;
  CandidateScorer targets_;
  FieldModel short_;
  FieldModel long_;

  // Distances to the next labels and to the last target; kNowhere if there is none.
  std::array<std::uint32_t, kNearest> nearest_{};
  static constexpr std::uint32_t kNowhere = 0x7777777;
  std::unordered_map<std::uint64_t, std::uint32_t> lastDistances_;
  std::vector<std::uint32_t> candidates_;
  std::vector<std::uint64_t> features_;
};

}  // namespace silpack::ooffice
