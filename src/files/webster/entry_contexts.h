#pragma once

#include <span>

#include "core/contexts/context.h"
#include "files/webster/entry_state.h"

namespace silpack::webster {

/// The contexts that rely on how an entry of the dictionary is built.
std::span<const ContextOf<EntryState>> entryContexts();

}  // namespace silpack::webster
