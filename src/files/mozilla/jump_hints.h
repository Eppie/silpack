#pragma once

#include <cstdint>
#include <span>

#include "files/mozilla/alpha_instruction_coder.h"

namespace silpack::mozilla {

// A call through a register has some spare bits, which tell the processor where the call is likely
// to go. The linker knew this from the global offset table.

/// Replaces these bits by how far they are from what they should be, which is almost always 0.
void subtractPredictedJumpHints(CodeSection& code);
/// Inverse of subtractPredictedJumpHints(). Only this needs the values of the slots.
void addPredictedJumpHints(CodeSection& code);

}  // namespace silpack::mozilla
