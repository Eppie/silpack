#pragma once

#include <cstddef>
#include <span>

#include "core/bytes.h"
#include "core/coding/arithmetic_coder.h"

namespace silpack {

// One immutable entry per archive type. Models and other mutable state
// belong to individual streams, never to the registry.
struct FileFormat {
  /// Reject unrelated inputs before writing any bits. A successful probe can
  /// use the parsed data immediately, without a cache or a second parse.
  bool (*tryEncode)(ByteView input, ArithmeticEncoder& encoder);
  Bytes (*decode)(ArithmeticDecoder& decoder, std::size_t size);
};

/// The formats to choose from. Compressed files store a position in this list, so new
/// formats go at the end. A file that matches none of them is handled without any
/// knowledge about it.
using FormatList = std::span<const FileFormat>;

Bytes compress(ByteView input, FormatList formats);

/// Inverse of compress(), given the same formats.
/// The limit applies to the output and individual expanded streams.
Bytes decompress(ByteView input, FormatList formats, std::size_t limit = kDefaultDecodeLimit);

}  // namespace silpack
