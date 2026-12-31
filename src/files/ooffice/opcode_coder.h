#pragma once

#include <cstdint>
#include <vector>

#include "core/symbols/candidate_scorer.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"
#include "files/ooffice/x86_instruction_state.h"

namespace silpack::ooffice {

// Codes what an instruction does and which registers it uses: prefixes, opcode, ModRM and SIB.
class OpcodeCoder {
 public:
  OpcodeCoder(FieldCoder& coder, const X86InstructionState& state);

  /// Codes one byte of the prefixes and the opcode. `soFar` holds those before it.
  std::uint8_t codeOpcodeByte(std::uint8_t byte, std::uint32_t soFar);
  std::uint8_t codeModRm(std::uint8_t modRm);
  std::uint8_t codeSib(std::uint8_t sib);

 private:
  using Guess = FieldModel::Guess;

  static constexpr std::size_t kRegisterFeatures = 32;

  std::uint32_t codeRegister(std::uint32_t reg, int operand);
  std::uint32_t codeOperand(std::uint32_t operand, int reg);

  /// Describes every register as a candidate. `kind` and `rankedKind` say what the register is
  /// wanted for: the first may go into detail, the second should not depend on register numbers.
  void describeRegisters(CandidateScorer& scorer, std::uint64_t kind, std::uint64_t rankedKind, bool isBase);

  template <typename Value>
  Guess guess(std::size_t match, Value value) const;

  FieldCoder& coder_;
  const X86InstructionState& state_;
  CandidateScorer opcodeRegisters_;
  CandidateScorer registers_;
  CandidateScorer bases_;
  FieldModel opcode_;
  FieldModel register_;
  FieldModel operand_;
  FieldModel sib_;
  std::vector<std::uint64_t> features_;
};

}  // namespace silpack::ooffice
