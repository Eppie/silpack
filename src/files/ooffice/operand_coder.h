#pragma once

#include <cstdint>
#include <vector>

#include "core/symbols/candidate_scorer.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"
#include "files/ooffice/address_book.h"
#include "files/ooffice/x86_instruction_state.h"

namespace silpack::ooffice {

// Codes the numbers in an instruction, other than addresses: displacements and immediates.
class OperandCoder {
 public:
  OperandCoder(FieldCoder& coder, const X86InstructionState& state, const PeImage& layout, ByteView outline);

  /// The displacement of an operand in the stack frame, of 1 or 4 bytes. It is coded as an offset
  /// from the return address, which stays the same for a variable while the stack pointer moves.
  std::int32_t codeFrameOffset(std::int32_t offset, int size);
  /// Any other displacement of 1 byte.
  std::int32_t codeSmallDisplacement(std::int32_t displacement);
  std::int32_t codeSmallImmediate(std::int32_t immediate);
  /// An immediate of 2 bytes. `expected` is -1 if nothing particular is expected.
  std::int32_t codeWord(std::int32_t immediate, int expected);

  enum class Kind { kDisplacement, kImmediate };
  /// A displacement or immediate of 4 bytes, which may be an address.
  std::int32_t codeNumber(std::int32_t number, Kind kind);

  const AddressBook& addressBook() const { return addressBook_; }

 private:
  using Guess = FieldModel::Guess;

  static constexpr std::size_t kVariableFeatures = 16;

  static constexpr std::size_t kNumberFeatures = 14;

  void describeVariables(int size);
  /// Describes what a number may be: a new address, or else the place of a field.
  void describeNumbers(Kind kind, std::uint64_t mentionKind);
  void describeFields();
  void describeVariable(std::int32_t offset, const AccessedPlaces::Place* variable, std::uint64_t origin,
                        std::uint32_t rank);

  template <typename Value>
  Guess guess(std::size_t match, Value value) const;
  template <typename Value>
  Guess guessByte(std::size_t match, std::uint32_t soFar, int byte, Value value) const;

  FieldCoder& coder_;
  const X86InstructionState& state_;
  AddressBook addressBook_;
  CandidateScorer variables_;
  CandidateScorer addresses_;
  CandidateScorer fields_;
  FieldModel frameOffset_;
  FieldModel smallDisplacement_;
  FieldModel smallImmediate_;
  FieldModel word_;
  FieldModel displacement_;
  FieldModel immediate_;

  std::vector<std::uint32_t> candidates_;
  std::vector<std::uint64_t> features_;
};

}  // namespace silpack::ooffice
