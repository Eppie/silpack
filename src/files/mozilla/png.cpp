#include "files/mozilla/png.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>

#include "core/deflate/deflate.h"

namespace silpack::mozilla {
namespace {

using std::size_t;
using std::uint8_t;

std::uint32_t bigEndian(ByteView data, size_t offset) {
  std::uint32_t n = 0;
  for (size_t i = 0; i < 4; ++i) n = (n << 8) | data[offset + i];
  return n;
}

struct Image {
  size_t start;  // first byte of Deflate, after the zlib header
  size_t length;
  size_t rowBytes;
  size_t height;
  size_t channels;

  size_t size() const { return height * (1 + rowBytes); }
};

// The predictor specified by a PNG scanline. Left, above and upper left
// refer to samples of the same color channel.
int estimate(int filter, int left, int above, int corner) {
  switch (filter) {
    case 1: return left;
    case 2: return above;
    case 3: return (left + above) / 2;
    case 4: {
      const auto l = std::abs(above - corner), a = std::abs(left - corner),
                 c = std::abs(left + above - 2 * corner);
      return l <= a && l <= c ? left : a <= c ? above : corner;
    }
    default: return 0;
  }
}

// Store the filter bytes together before the pixels, so icons with different
// residuals can still share identical patches.
void convert(const Image& image, Bytes& rows, bool restore) {
  Bytes result(rows.size());
  Bytes& plain = restore ? rows : result;
  Bytes& filtered = restore ? result : rows;
  for (size_t y = 0; y < image.height; ++y) {
    const size_t start = y * (1 + image.rowBytes);
    if (restore)
      filtered[start] = plain[y];
    else
      plain[y] = filtered[start];
    for (size_t x = 0; x < image.rowBytes; ++x) {
      const size_t i = image.height + y * image.rowBytes + x;
      const int left = x < image.channels ? 0 : plain[i - image.channels];
      const int above = y == 0 ? 0 : plain[i - image.rowBytes];
      const int corner = y == 0 || x < image.channels ? 0 : plain[i - image.rowBytes - image.channels];
      const int prediction = estimate(plain[y], left, above, corner);
      const size_t j = start + 1 + x;
      if (restore)
        filtered[j] = static_cast<uint8_t>(plain[i] - prediction);
      else
        plain[i] = static_cast<uint8_t>(filtered[j] + prediction);
    }
  }
  rows.swap(result);
}

std::optional<Image> findImage(ByteView file) {
  // Non-interlaced, one byte per channel.
  if (file.size() < 33 || bigEndian(file, 0) != 0x89504e47 || bigEndian(file, 4) != 0x0d0a1a0a ||
      bigEndian(file, 8) != 13 || bigEndian(file, 12) != 0x49484452 || file[24] != 8 || file[28] != 0)
    return {};
  const size_t channels = file[25] == 6 ? 4 : file[25] == 4 ? 2 : file[25] == 2 ? 3 : file[25] == 0 ? 1 : 0;
  const size_t width = bigEndian(file, 16), height = bigEndian(file, 20);
  if (!channels || !width || !height || width > 4096 || height > 4096) return {};
  for (size_t i = 33; i + 12 <= file.size();) {
    const size_t size = bigEndian(file, i);
    // IDAT. Keep both bytes of the zlib header and all four bytes of Adler-32.
    if (bigEndian(file, i + 4) == 0x49444154 && size > 6)
      return Image{i + 10, size - 6, width * channels, height, channels};
    i += 12 + size;
  }
  return {};
}

Bytes replaceBlock(ByteView file, const Image& image, size_t length, ByteView block) {
  const auto tail = file.subspan(image.start + length);
  const auto start = file.first(image.start);
  Bytes result(start.begin(), start.end());
  result.insert(result.end(), block.begin(), block.end());
  result.insert(result.end(), tail.begin(), tail.end());
  return result;
}

}  // namespace

std::optional<Bytes> expandPng(ByteView file) {
  const auto image = findImage(file);
  if (!image || image->start + image->length + 8 > file.size()) return {};
  const auto compressed = file.subspan(image->start, image->length);
  auto rows = rfc1951::decodeBlocks(compressed);
  if (!rows || rows->contents.size() != image->size() || rows->blockLengths.size() != 1 ||
      !std::ranges::equal(compressed, rfc1951::encodeBlocks(*rows, true)))
    return {};
  convert(*image, rows->contents, false);
  return replaceBlock(file, *image, image->length, rows->contents);
}

Bytes restorePng(ByteView& stream, size_t originalSize) {
  const auto image = findImage(stream);
  if (!image || image->start + image->length + 8 > originalSize)
    throw std::runtime_error("invalid PNG header");
  const size_t expanded = originalSize - image->length + image->size();
  if (expanded > stream.size()) throw std::runtime_error("truncated PNG pixels");
  const auto raw = stream.subspan(image->start, image->size());
  // One block. There can be at most one token per input byte.
  rfc1951::Inflated rows = {Bytes(raw.begin(), raw.end()), {raw.size()}};
  convert(*image, rows.contents, true);
  Bytes coded = rfc1951::encodeBlocks(rows, true);
  if (coded.size() != image->length) throw std::runtime_error("wrong PNG length");
  auto result = replaceBlock(stream.first(expanded), *image, image->size(), coded);
  stream = stream.subspan(expanded);
  return result;
}

}  // namespace silpack::mozilla
