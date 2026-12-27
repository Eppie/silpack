#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/bytes.h"
#include "files/samba/screenshot.h"

// GIF files store their pixels compressed, by a method called LZW: a table of phrases
// grows along the way, and each code stands for the longest phrase in it that fits. To
// predict the pixels we need them plain. Packing them again gives back the same file,
// because the programs that made these files all did it the standard way. The few places
// where they did not are noted.
namespace silpack::samba {

// A place where the program that made the file did not use the longest phrase.
struct LzwException {
  std::uint32_t step = 0;    // how many codes came before, not counting the first
  std::uint32_t length = 0;  // of the phrase, in pixels; 0 means that the table was cleared
};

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
  int pixelBits = 0;
  Bytes pixels;  // positions in the palette, row by row
  std::optional<Screenshot> screenshot;  // what it was made from, if we know that

  std::uint32_t spareBytes = 0;  // zeros at the end of the packed pixels
  std::uint32_t blockSize = 255;  // of all blocks but the odd ones and the last
  std::vector<OddBlock> oddBlocks;
  std::vector<LzwException> exceptions;
};

struct Gif {
  Bytes frame;  // the file without the packed pixels
  std::vector<GifPicture> pictures;
};

/// Returns nothing if packGif() would not give the same file.
std::optional<Gif> unpackGif(ByteView file);
Bytes packGif(const Gif& gif);

/// Finds the frame at the start of `input`, and what it says about the pictures: all but
/// their pixels, block sizes and exceptions. Returns nothing if there is no whole frame.
std::optional<Gif> readGifFrame(ByteView input);

}  // namespace silpack::samba
