#pragma once

#include <span>

#include "core/contexts/context.h"
#include "core/input/history.h"

namespace silpack {

// The contexts that every file gets.

/// The last few bytes, whatever they mean. In order: longer contexts come later.
std::span<const ContextOf<History>> lastBytesContexts();
/// Parts of the last few bytes, tokens, and what followed the same bytes before.
std::span<const ContextOf<History>> patternContexts();

}  // namespace silpack
