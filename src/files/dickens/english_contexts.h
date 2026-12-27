#pragma once

#include <span>

#include "core/contexts/context.h"
#include "files/dickens/english_state.h"

namespace silpack::dickens {

/// Contexts for English text: words that tend to follow each other, sentences and quotes.
std::span<const ContextOf<EnglishState>> englishContexts();

}  // namespace silpack::dickens
