#pragma once

#include <cstdint>
#include <optional>

#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"
#include "files/ooffice/code_state.h"

namespace silpack::ooffice {

// Codes which functions are called, and which of those that were called ahead of time starts
// at a certain place.
class CallCoder {
 public:
  using Id = FunctionTable::Id;

  CallCoder(FieldCoder& coder, CodeState& state);

  // What the compressor knows about the target of a call.
  struct Target {
    std::uint32_t address = 0;
    bool startsLater = false;  // it is ahead, and codeStart() will be called for it
    bool isImport = false;
  };

  /// A function that gets called, or jumped to with `isTailCall`.
  Id codeFunction(const Target& target, bool isTailCall);
  /// A function starts at `position`. Returns its number.
  Id codeStart(std::uint32_t position);
  /// How many bytes of arguments the call removes. `what` tells apart what is called: 0 for a
  /// function of this program, 1 for one of another, and anything else for an indirect call.
  int codePopped(int popped, std::uint64_t what);

 private:
  using Guess = FieldModel::Guess;

  // How a function is referred to, or else its number.
  enum Reference : std::uint32_t { kAhead, kImportAhead, kUnreferenced, kAddress, kFirstNumber = 8 };
  static constexpr std::uint32_t kReferences = 1 << 16;

  std::uint32_t chooseReference(const Target& target) const;
  std::uint32_t codeReference(std::uint32_t reference, bool isTailCall);
  /// A number below 2^16 that is most likely small or near `last`.
  std::uint32_t codeRank(FieldModel& model, std::uint32_t rank, std::uint32_t last, std::uint64_t kind);

  FieldCoder& coder_;
  CodeState& state_;
  FieldModel reference_;
  FieldModel unreferenced_;
  FieldModel address_;
  FieldModel start_;
  FieldModel startRank_;
  FieldModel popped_;
  std::uint32_t lastUnreferenced_ = 0;
  std::array<std::uint32_t, 2> lastStarts_{};
  std::uint64_t lastKinds_ = 0;  // of starts
};

}  // namespace silpack::ooffice
