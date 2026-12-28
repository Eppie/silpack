#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "core/bytes.h"

// Raw DEFLATE streams (RFC 1951). The enclosing format supplies the wrapper
// and checksums and verifies that recompression gives the original bytes.
namespace silpack::rfc1951 {

// Reproduce a stream with known block boundaries. Stored blocks don't give
// token counts, so this mode accepts only fixed and dynamic blocks.
struct Inflated {
  Bytes contents;
  std::vector<std::size_t> blockLengths;  // literals and matches per block
};

/// Requires the end of the last block to be in the last byte.
std::optional<Inflated> decodeBlocks(ByteView input);
/// PNG's filtered strategy rejects matches up to five bytes long.
Bytes encodeBlocks(const Inflated& inflated, bool filtered = false);

// Alternatively, let the compressor choose the block boundaries and use
// stored blocks where that is cheaper. Supports levels 1 and 6.
std::optional<Bytes> decodePrefix(ByteView input);
Bytes encodeStream(ByteView content, int level);

}  // namespace silpack::rfc1951
