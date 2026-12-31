#include "suite.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

#include "core/gif/gif.h"
#include "files/mozilla/gif.h"
#include "files/samba/samba_gif.h"

namespace tests {
namespace {

using namespace silpack;

// A one-column picture with a two-entry global color table.
const Bytes kHeader = {'G', 'I', 'F', '8', '9', 'a', 1, 0, 5, 0, 0x80, 0, 0, 0, 0, 0, 255, 255, 255};

bool interlaced() {
  Bytes file = kHeader;
  file.insert(
      file.end(),
      {0x21, 0xF9, 4, 1, 0,    0,    2,    0,           // transparent index 2
       0x2C, 0,    0, 0, 0,    1,    0,    5, 0, 0xC1,  // interlaced, four local colors
       0,    0,    0, 1, 2,    3,    4,    5, 6, 7,
       8,    9,    2, 3, 0x44, 0x34, 0x50, 0,  // clear, 0, 1, 2, 3, 0, end, with a change of code width
       0x3b});
  const auto raw = samba::unpackGif(file);
  const auto ordered = mozilla::unpackGif(file);
  if (!raw || raw->pictures.size() != 1 || !ordered || ordered->frames.size() != 1) return false;
  const auto& picture = raw->pictures.front();
  const auto& frame = ordered->frames.front();
  if (picture.pixels != Bytes{0, 1, 2, 3, 0} || frame.colorIndices != Bytes{0, 3, 2, 0, 1}) return false;
  if (!frame.isInterlaced || frame.palette.size() != 4 || frame.palette[1] != 0x010203 ||
      frame.palette[2] != mozilla::GifFrame::kTransparent || picture.colors.size() != 12)
    return false;
  if (samba::packGif(*raw) != file || mozilla::packGif(*ordered) != file) return false;

  Bytes pair = ordered->outline;
  pair.insert(pair.end(), ordered->outline.begin(), ordered->outline.end());
  ByteView outlines = pair;
  const auto first = mozilla::readOutline(outlines);
  return first.frames.size() == 1 && first.frames[0].palette == frame.palette &&
         first.outline == ordered->outline && std::ranges::equal(outlines, ordered->outline);
}

bool earlyClears() {
  Bytes file = kHeader;
  // Clear before each pixel. The middle sub-block is short and the final
  // byte after the end code is padding.
  file.insert(file.end(),
              {0x2C, 0, 0, 0, 0, 1, 0, 5, 0, 0, 2, 3, 0x0C, 0xC1, 0x30, 1, 0x44, 2, 1, 0, 0, 0x3B});
  const auto recorded = samba::unpackGif(file);
  const auto preserved = mozilla::unpackGif(file);
  if (!recorded || recorded->pictures.size() != 1 || !preserved || !preserved->frames.empty()) return false;
  const auto& p = recorded->pictures[0];
  if (p.pixels != Bytes{1, 0, 1, 1, 0} || p.blockSize != 3 || p.spareBytes != 1 || p.exceptions.size() != 4 ||
      p.oddBlocks.size() != 1 || p.oddBlocks[0].number != 1 || p.oddBlocks[0].size != 1)
    return false;
  const auto frame = samba::readGifFrame(recorded->frame);
  return frame && frame->pictures.size() == 1 && frame->pictures[0].place == p.place &&
         samba::packGif(*recorded) == file && mozilla::packGif(*preserved) == file;
}

bool replacePhrase() {
  // The second zero uses one pixel even though code 6 already represents
  // a pair of zeros. Its replacement, code 7, must encode the last pair.
  const Bytes pixels(4, 0);
  const std::array shorter{gif::LzwException{1, 1}};
  const auto packed = gif::encodeLzw(pixels, 2, gif::kMaxCodes, shorter);
  if (packed != Bytes{0x04, 0x5e}) return false;  // clear, 0, 0, 7, end
  gif::LzwTrace trace;
  const auto restored = gif::decodeLzw(packed, {4, 1, false, {}, std::nullopt, 2}, &trace);
  return restored && *restored == pixels && trace.exceptions.size() == 1 && trace.exceptions[0].step == 1 &&
         trace.exceptions[0].length == 1;
}

bool tableLimits() {
  // Enough distinct phrases to force multiple dictionary resets.
  Bytes pixels(20000);
  std::uint32_t state = 42;
  for (auto& pixel : pixels) {
    state = 1664525u * state + 1013904223u;
    pixel = static_cast<std::uint8_t>(state >> 24);
  }
  const gif::Image image{pixels.size(), 1, false, {}, std::nullopt, 8};
  for (const auto limit : {257u, 4097u}) {
    try {
      (void)gif::encodeLzw(pixels, 8, limit);
      return false;
    } catch (const std::invalid_argument&) {
    }
  }
  for (const auto limit : {4093u, 4095u, 4096u}) {
    const auto compressed = gif::encodeLzw(pixels, 8, limit);
    const auto decoded = gif::decodeLzw(compressed, image);
    if (!decoded || *decoded != pixels) return false;
  }
  return true;
}

bool truncated() {
  Bytes file = kHeader;
  // A phrase whose last pixel overlaps the start of its own output.
  file.insert(file.end(), {0x2C, 0, 0, 0, 0, 1, 0, 3, 0, 0, 2, 2, 0x84, 0x0B, 0, 0x3B});
  const auto image = mozilla::unpackGif(file);
  if (!image || image->frames.size() != 1 || image->frames[0].colorIndices != Bytes{0, 0, 0}) return false;
  for (std::size_t n = 0; n < file.size(); ++n) {
    const auto prefix = ByteView(file).first(n);
    if (mozilla::unpackGif(prefix) || samba::unpackGif(prefix)) return false;
  }
  return true;
}

}  // namespace

void testGif(Suite& suite) {
  suite.check(interlaced(), "GIF interlacing, local palette and transparency");
  suite.check(earlyClears(), "GIF phrase exceptions, irregular blocks and fallback");
  suite.check(replacePhrase(), "GIF shorter phrase replaces an existing dictionary code");
  suite.check(tableLimits(), "GIF LZW dictionary limits");
  suite.check(truncated(), "GIF overlapping phrases and truncated input");
}

}  // namespace tests
