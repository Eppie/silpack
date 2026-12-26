#pragma once

#include <vector>

#include "core/contexts/context.h"
#include "files/samba/text_state.h"

namespace silpack::samba {

/// `state` must outlive the contexts.
std::vector<Context> textContexts(const TextState& state);

}  // namespace silpack::samba
