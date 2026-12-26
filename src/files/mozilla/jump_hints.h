#pragma once

#include <cstdint>
#include <span>

#include "files/mozilla/code_coder.h"

namespace silpack::mozilla {

// A call through a register has some spare bits, which tell the processor where the call is likely
// to go. The linker knew this from the global offset table.

/// Replaces these bits by how far they are from what they should be, which is almost always 0.
void removeJumpHints(CodeSection& code);
/// Inverse of removeJumpHints(). Only this needs the values of the slots.
void restoreJumpHints(CodeSection& code);

}  // namespace silpack::mozilla
