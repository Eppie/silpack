#pragma once

#include <cstddef>
#include <optional>

#include "core/bytes.h"

namespace silpack::mozilla {

/// For a PNG with a single reproducible Deflate block, leave the container intact
/// and replace the compressed bytes by the row filters and unfiltered pixels.
std::optional<Bytes> expandPng(ByteView file);

/// Consume the expanded image at the front of the stream. The manifest gives
/// the original file size. The PNG header gives the size of the pixels.
Bytes restorePng(ByteView& stream, std::size_t originalSize);

}  // namespace silpack::mozilla
