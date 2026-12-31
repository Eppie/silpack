#pragma once

#include "core/contexts/context.h"
#include "core/text/text_state.h"

#include "core/array.h"

namespace silpack::text {

/// `state` must outlive the contexts.
Array<Context> structuredTextContexts(const TextState& state);

}  // namespace silpack::text
