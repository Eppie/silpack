#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/bytes.h"

namespace silpack::mozilla {

// One picture of a GIF file. An animation has several.
struct GifFrame {
  /// Stands for the background in a palette.
  static constexpr std::uint32_t kTransparent = 0xFFFFFFFF;

  std::size_t width = 0;
  std::size_t height = 0;
  bool isInterlaced = false;
  std::vector<std::uint32_t> palette;
  Bytes colorIndices;  // numbers of colors in the palette, row by row from the top
};

// A GIF file without its LZW compression.
struct Gif {
  Bytes outline;  // everything but the pixels
  std::vector<GifFrame> frames;
};

/// Returns nothing if compressing the pixels again would not lead to the same file.
std::optional<Gif> unpackGif(ByteView file);

/// Reads the outline of one file from the start of `outlines`, and moves on to the next. The
/// frames have no pixels yet.
Gif readOutline(ByteView& outlines);

/// Inverse of unpackGif().
Bytes packGif(const Gif& gif);

}  // namespace silpack::mozilla
