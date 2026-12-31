#pragma once

#include <cstdint>
#include <vector>

#include "core/symbols/candidate_scorer.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"
#include "files/ooffice/x86_instruction_state.h"

namespace silpack::ooffice {

// Codes the tables of switch statements, which stand between the code. The first kind
// lists where the cases are. If there are many values with few cases, a second table of bytes says
// which entry of the first to use for each value.
class JumpTableCoder {
 public:
  JumpTableCoder(FieldCoder& coder, const X86InstructionState& state);

  /// How many cases there are. The comparison before the switch suggests a number.
  std::uint32_t codeSize(std::uint32_t size, std::uint32_t expected);

  /// Starts a table. `defaultCase` is where values go that are not in the table.
  void begin(std::uint32_t defaultCase);
  /// The next case, counted from the start of the function: a number below 2^24.
  std::uint32_t codeCase(std::uint32_t offset);
  /// The next byte of a table of the second kind.
  std::uint8_t codeIndex(std::uint8_t index);

 private:
  static constexpr std::size_t kFeatures = 8;

  void describePlaces();

  FieldCoder& coder_;
  const X86InstructionState& state_;
  CandidateScorer places_;
  FieldModel size_;
  FieldModel case_;
  FieldModel index_;

  std::uint32_t last_ = 0;
  std::uint32_t beforeLast_ = 0;
  std::uint32_t most_ = 0;
  std::uint32_t count_ = 0;
  std::uint32_t defaultCase_ = 0;
  std::vector<std::uint32_t> uses_;  // of each place
  std::vector<std::uint32_t> candidates_;
  std::vector<std::uint64_t> features_;
};

}  // namespace silpack::ooffice
