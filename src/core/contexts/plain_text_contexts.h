#pragma once

#include <span>

#include "core/contexts/context.h"
#include "core/input/word_state.h"

namespace silpack {

/// For files with text in them: the current word with the words before it, and the last
/// few bytes of the plain text.
std::span<const ContextOf<WordState>> plainTextContexts();

}  // namespace silpack
