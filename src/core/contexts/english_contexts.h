#pragma once

#include <span>

#include "core/contexts/context.h"
#include "core/input/english_words.h"

namespace silpack {

/// For English text: the word so far, together with what the words before it say about it.
std::span<const ContextOf<EnglishWords>> englishContexts();

}  // namespace silpack
