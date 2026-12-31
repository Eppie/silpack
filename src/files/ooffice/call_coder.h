#pragma once

#include <cstdint>
#include <optional>

#include "core/symbols/candidate_scorer.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"
#include "files/ooffice/call_memory.h"
#include "files/ooffice/x86_instruction_state.h"

namespace silpack::ooffice {

// Codes which functions are called, and which of those that were called ahead of time starts
// at a certain place.
class CallCoder {
 public:
  using Id = FunctionTable::Id;

  CallCoder(FieldCoder& coder, X86InstructionState& state);

  // What the compressor knows about the target of a call.
  struct Target {
    std::uint32_t address = 0;
    bool startsLater = false;  // it is ahead, and codeStart() will be called for it
    FunctionTable::Use use = FunctionTable::Use::kCall;
  };

  // How an instruction refers to a function.
  enum class Manner : std::uint8_t { kCall, kTailCall, kAddress };

  Id codeFunction(const Target& target, Manner manner);
  /// A function starts at `position`. Returns its number.
  Id codeStart(std::uint32_t position);
  /// How many bytes of arguments the call removes. `what` tells apart what is called: 0 for a
  /// function of this program, 1 for one of another, and anything else for an indirect call.
  int codePopped(int popped, std::uint64_t what);

 private:
  using Guess = FieldModel::Guess;

  // How a function is referred to, or else its number.
  enum Reference : std::uint32_t { kAhead, kUnreferenced = kAhead + FunctionTable::kUses, kAddress };

  Id findFunction(const Target& target, Manner manner);
  std::uint32_t chooseReference(const Target& target) const;
  std::uint32_t codeReference(std::uint32_t reference, Manner manner);
  /// One of several functions, by its place in a list. The candidates must have been described.
  Id codeChoice(FieldModel& model, CandidateScorer& scorer, const std::vector<Id>& ids, Id id,
                std::uint64_t kind, std::uint32_t& last);
  void describeStarts(const std::vector<Id>& ids, FunctionTable::Use use, std::uint32_t position);
  void describeUnreferenced(const std::vector<Id>& ids, Manner manner);
  /// Calls `describe` with the places of the latest functions in a list and those around the last
  /// choice, and how many steps they are from that.
  template <typename Describe>
  void forLikelyPlaces(std::size_t size, std::uint32_t last, Describe describe) const;

  FieldCoder& coder_;
  X86InstructionState& state_;
  CallMemory memory_;
  CandidateScorer candidates_;
  std::vector<std::uint32_t> numbers_;
  CandidateScorer unreferencedCandidates_;
  CandidateScorer startCandidates_;
  std::vector<std::uint64_t> features_;
  FieldModel reference_;
  FieldModel unreferenced_;
  FieldModel address_;
  FieldModel start_;
  FieldModel startRank_;
  FieldModel popped_;
  // Where the last choices were in their lists.
  std::uint32_t lastUnreferenced_ = 0;
  std::array<std::uint32_t, FunctionTable::kUses> lastStarts_{};
  std::array<std::uint32_t, FunctionTable::kUses> lastCallers_{};  // of the functions that started
  std::uint64_t lastKinds_ = 0;                                    // of starts
};

}  // namespace silpack::ooffice
