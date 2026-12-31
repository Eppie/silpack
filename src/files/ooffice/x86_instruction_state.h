#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "files/ooffice/accessed_places.h"
#include "files/ooffice/code_history.h"
#include "files/ooffice/function_table.h"
#include "files/ooffice/jump_labels.h"
#include "files/ooffice/machine.h"

namespace silpack::ooffice {

// Everything known about the code up to the current position: what the coders of the fields
// base their predictions on.
class X86InstructionState {
 public:
  void enterFunction(std::uint32_t start);
  /// Starts the next instruction. `current` gets filled in as its fields become known.
  void beginInstruction(std::uint32_t position);
  /// Takes in the finished instruction. `popped` is as for Machine::execute().
  void endInstruction(int popped);
  /// Takes in something between the functions that is not code.
  void skipPadding(std::uint8_t byte);

  /// Whether the function seems to be complete before this position.
  bool isFunctionComplete(std::uint32_t position) const;

  /// Number of instructions back from the end of the current branch. A
  /// branch to itself is one back. Zero means there is no such instruction.
  std::uint32_t stepsBack(std::uint32_t target) const {
    if (target == current.position) return 1;
    for (std::size_t age = 1; age <= history.size() - startedAt; ++age) {
      const auto pos = last(age).position;
      if (pos == target) return 1 + static_cast<std::uint32_t>(age);
      if (pos < target) break;
    }
    return 0;
  }

  /// Byte address of a previously coded instruction in this function.
  std::uint32_t previousTarget(std::uint32_t steps) const {
    if (steps <= 1 || steps - 1 > history.size() - startedAt) return current.position;
    return last(steps - 1).position;
  }

  CodeInstruction current;
  Machine machine;
  CodeHistory history;
  JumpLabels labels;
  FunctionTable functions;
  AccessedPlaces variables;

  /// A finished instruction: 1 is the latest.
  const CodeInstruction& last(std::size_t age) const { return history.last(age); }

  /// Where the current function starts, and how many instructions there were before it.
  std::uint32_t functionStart = 0;
  std::size_t startedAt = 0;
  FunctionTable::Id function = kNoFunction;
  /// Whether this position can only be reached by a jump, and how many jumps come here.
  bool isAfterFlowEnd = true;
  int labelReferences = 0;

  /// What has filled the gaps between the last functions, 2 bits each.
  std::uint32_t lastGaps = 0;

  /// The latest calls, as numbers of functions, and the instructions since then.
  std::array<std::uint32_t, 3> lastCalls{};
  int sinceCall = kLongAgo;
  /// Hashes of the instructions since the last call or label: their forms, or just the opcodes.
  std::uint64_t formsSinceBreak = 0;
  std::uint64_t opcodesSinceBreak = 0;
  /// Where the last jump in this function went.
  std::uint32_t lastJump = 0;

  // A place in this function that the case of a switch may be at: where the code before it does not
  // continue, or where a jump goes.
  struct CasePlace {
    std::uint32_t position = 0;
    bool isAfterFlowEnd = false;
    bool isLabel = false;
  };
  std::vector<CasePlace> casePlaces;

  /// What the callers of this function tell about it: whether it removes arguments from the stack,
  /// and whether it gets an object. 0 if there were none.
  std::size_t knownFromCallers() const;

  /// The function last called with this in ecx, which is where methods expect their object.
  std::uint32_t lastMethod(Machine::Identity object) const;
  /// The places accessed by way of a pointer with this identity.
  const AccessedPlaces& fields(Machine::Identity pointer) const;
  /// The displacement last used with this base.
  std::uint64_t lastDisplacement(Machine::Identity base) const;
  /// The identity of the base of the current memory operand.
  Machine::Identity base() const { return machine.base(current.modRm, current.sib); }

  static constexpr int kLongAgo = 99;
  static constexpr std::uint32_t kNoFunction = ~0u;

 private:
  std::uint64_t canonicalForm() const;

  std::unordered_map<Machine::Identity, std::uint32_t> lastMethods_;
  std::unordered_map<Machine::Identity, std::uint64_t> lastDisplacements_;
  std::unordered_map<Machine::Identity, AccessedPlaces> fields_;
  Machine::Snapshot beforeSwitch_;
  bool isInSwitch_ = false;
  bool hasLeftFunction_ = false;  // by the last instruction
};

/// The smaller of two numbers of any type, for use in a hash or as a mixer set.
template <typename Number>
std::size_t atMost(Number value, std::size_t limit) {
  return std::min(static_cast<std::size_t>(value), limit);
}

}  // namespace silpack::ooffice
