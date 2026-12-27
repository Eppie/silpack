#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/bytes.h"

// Taking Deflate data (RFC 1951) apart, and making the very same bytes again from what
// was in it.
//
// The format leaves the compressor many choices. The usual one, at its default level, makes
// them by a fixed procedure, except for where one block ends and the next begins. So the
// contents and the lengths of the blocks are enough to repeat its work.
namespace silpack::mozilla {

struct Inflated {
  Bytes contents;
  /// The number of literals and matches in each block.
  std::vector<std::size_t> blockLengths;
};

/// Decompresses Deflate data. Returns nothing if it is broken or does not end at the end
/// of `deflated`.
std::optional<Inflated> inflate(ByteView deflated);

/// Compresses `inflated.contents` the way the usual compressor does. Gives the same bytes
/// that inflate() got if they came from there; the caller has to check.
/// The filtered strategy used by PNG encoders rejects matches up to five bytes.
Bytes deflate(const Inflated& inflated, bool filtered = false);

/// The checksum that zip files have for each of their members.
std::uint32_t crc32(ByteView data);

}  // namespace silpack::mozilla
