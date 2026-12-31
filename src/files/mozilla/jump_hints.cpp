#include "files/mozilla/jump_hints.h"

#include <cstddef>
#include <optional>

#include "files/mozilla/alpha.h"

namespace silpack::mozilla {
namespace {

constexpr std::uint32_t kHintMask = 0x3FFF;

/// Adds the expected hint to each call, or subtracts it.
void shiftJumpHints(CodeSection& code, bool add) {
  std::optional<std::uint64_t> callee;  // where the procedure register points to, if known
  std::uint64_t address = code.address;
  for (std::uint32_t& word : code.words) {
    address += 4;
    const std::uint32_t operation = field(word, 26, 6);
    if (operation == kLoadQuad && field(word, 21, 5) == kProcedureValue) {
      callee.reset();
      const std::uint64_t slot =
          (code.globalPointer + signExtend(field(word, 0, 16), 16) - code.gotAddress) / 8;
      if (field(word, 16, 5) == kGlobalPointer && slot < code.gotEntries.size())
        callee = code.gotEntries[slot].value;
    } else if (operation == kJump) {
      if (callee && field(word, 16, 5) == kProcedureValue) {
        const auto expected = static_cast<std::uint32_t>((*callee - address) / 4);
        word = (word & ~kHintMask) | ((add ? word + expected : word - expected) & kHintMask);
      }
      callee.reset();
    }
  }
}

}  // namespace

void subtractPredictedJumpHints(CodeSection& code) { shiftJumpHints(code, false); }
void addPredictedJumpHints(CodeSection& code) { shiftJumpHints(code, true); }

}  // namespace silpack::mozilla
