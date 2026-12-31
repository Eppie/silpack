#pragma once

#include <cstddef>
#include <optional>

#include "core/bytes.h"

// Most streams in PDF files are compressed with the "deflate" method, in a zlib wrapper.
// To predict the content we need it plain. The method leaves many choices to whoever
// compresses, but nearly all programs use the same library, so packing with the same
// strategy gives back the same bytes.
namespace silpack::samba {

struct ZlibStream {
  Bytes content;
  int level = 0;         // of effort, as asked of the library: 1 or 6
  std::size_t size = 0;  // of the packed stream
};

/// Unpacks the stream at the start of `input`. Returns nothing if there is none, or if
/// encodeZlibStream() would not give the same bytes.
std::optional<ZlibStream> decodeZlibPrefix(ByteView input);

Bytes encodeZlibStream(ByteView content, int level);

}  // namespace silpack::samba
