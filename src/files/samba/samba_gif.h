#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/bytes.h"
#include "core/gif/gif.h"
#include "files/samba/screenshot.h"

// GIF files store their pixels compressed, by a method called LZW: a table of phrases
// grows along the way, and each code stands for the longest phrase in it that fits. To
// predict the pixels we need them plain. Packing them again gives back the same file,
// because the programs that made these files all did it the standard way. The few places
// where they did not are noted.
namespace silpack::samba {

using LzwException = gif::LzwException;

// The packed pixels come in blocks. This is one of an unusual size.
struct OddBlock {
  std::uint32_t number = 0;  // how many blocks came before
  std::uint32_t size = 0;    // in bytes
};

struct GifPicture {
  std::size_t place = 0;  // where the packed pixels belong in the frame
  std::size_t width = 0;
  std::size_t height = 0;
  Bytes colors;  // red, green and blue of each entry of its palette
  int lzwMinimumCodeSize = 0;
  Bytes pixels;                          // positions in the palette, row by row
  std::optional<Screenshot> screenshot;  // what it was made from, if we know that

  std::uint32_t spareBytes = 0;   // zeros at the end of the packed pixels
  std::uint32_t blockSize = 255;  // of all blocks but the odd ones and the last
  std::vector<OddBlock> oddBlocks;
  std::vector<LzwException> exceptions;
};

struct SambaGif {
  Bytes frame;  // the file without the packed pixels
  std::vector<GifPicture> pictures;
};

/// Returns nothing if packGif() would not give the same file.
std::optional<SambaGif> unpackGif(ByteView file);
Bytes packGif(const SambaGif& gif);

/// Finds the frame at the start of `input`, and what it says about the pictures: all but
/// their pixels, block sizes and exceptions. Returns nothing if there is no whole frame.
std::optional<SambaGif> readGifFrame(ByteView input);

}  // namespace silpack::samba
