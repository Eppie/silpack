#pragma once

#include <span>

#include "core/contexts/context.h"
#include "core/input/tar_state.h"

namespace silpack {

/// For tars: the headers and the padding around the files.
std::span<const ContextOf<TarState>> tarContexts();

}  // namespace silpack
