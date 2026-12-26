#pragma once

#include "bytes.h"

namespace xmlpack {

Bytes compress(ByteView input);

/// Inverse of compress().
Bytes decompress(ByteView input);

}  // namespace xmlpack
