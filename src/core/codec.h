#pragma once

#include <span>

#include "core/bytes.h"
#include "core/file_format.h"

namespace silpack {

/// The formats to choose from. Compressed files store a position in this list, so new
/// formats go at the end. A file that matches none of them is handled without any
/// knowledge about it.
using FormatList = std::span<const FileFormat* const>;

Bytes compress(ByteView input, FormatList formats);

/// Inverse of compress(), given the same formats.
Bytes decompress(ByteView input, FormatList formats);

}  // namespace silpack
