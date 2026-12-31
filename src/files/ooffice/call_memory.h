#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "files/ooffice/x86_instruction_state.h"

namespace silpack::ooffice {

// Remembers how functions were called before, to judge which one the next call is likely for.
class CallMemory {
 public:
  using Id = FunctionTable::Id;
  static constexpr std::size_t kFeatures = 18;

  explicit CallMemory(const X86InstructionState& state) : state_(state) {}

  /// Finds the functions that the current instruction may refer to, and describes them for a
  /// CandidateScorer. `manner` tells calls from jumps and such.
  void findCandidates(std::uint64_t manner);
  const std::vector<Id>& candidates() const { return candidates_; }
  const std::vector<std::uint64_t>& features() const { return features_; }

  /// Notes that the current instruction refers to a function.
  void note(Id id);

 private:
  static constexpr std::size_t kSuccessors = 6;

  struct Usage {
    std::uint32_t calls = 0;
    std::uint32_t lastCaller = 0;
    std::uint64_t formBefore = 0;  // of the instruction before the last call
    std::uint64_t instructionBefore = 0;
    std::uint64_t argument = 0;
    std::uint64_t object = 0;
    bool hadObject = false;
    std::uint32_t listed = 0;  // when it was last a candidate
  };
  using Successors = std::array<Id, kSuccessors>;

  void describe(Id id, std::uint64_t manner, std::size_t rank);
  Usage& usage(Id id);

  const X86InstructionState& state_;
  std::vector<Usage> usages_;
  std::vector<Id> recent_;                         // latest last, each once
  std::unordered_map<Id, Successors> successors_;  // of each function: what was called next
  Successors next_{};                              // of the last call
  std::uint32_t round_ = 0;
  std::vector<Id> candidates_;
  std::vector<std::uint64_t> features_;
};

}  // namespace silpack::ooffice
