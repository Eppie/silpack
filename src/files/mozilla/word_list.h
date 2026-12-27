#pragma once

#include "core/bytes.h"

namespace silpack::mozilla {

/// Every different string in quotes and every different word of a text, each followed by a zero.
/// Programs have many of them among their constants.
Bytes listWords(ByteView text);

}  // namespace silpack::mozilla
