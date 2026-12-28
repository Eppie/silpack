#pragma once

#include <span>

#include "core/bytes.h"
#include "core/coding/arithmetic_coder.h"

namespace silpack {

// One immutable entry per archive type. Models and other mutable state
// belong to individual streams, never to the registry.
struct FileFormat {
  bool (*matches)(ByteView input);
  void (*encode)(ByteView input, ArithmeticEncoder& encoder);
  Bytes (*decode)(ArithmeticDecoder& decoder, std::size_t size);
};

/// The formats to choose from. Compressed files store a position in this list, so new
/// formats go at the end. A file that matches none of them is handled without any
/// knowledge about it.
using FormatList = std::span<const FileFormat>;

Bytes compress(ByteView input, FormatList formats);

/// Inverse of compress(), given the same formats.
Bytes decompress(ByteView input, FormatList formats);

}  // namespace silpack
