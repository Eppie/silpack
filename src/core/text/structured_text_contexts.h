#pragma once

#include <vector>

#include "core/contexts/context.h"
#include "core/text/text_state.h"

namespace silpack::text {

/// `state` must outlive the contexts.
std::vector<Context> structuredTextContexts(const TextState& state);

}  // namespace silpack::text
