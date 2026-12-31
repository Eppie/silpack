#include "files/mozilla/gif.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

#include "core/gif/gif.h"

namespace silpack::mozilla {
namespace {

constexpr std::size_t kMaxPixels = std::size_t{1} << 26;
using gif::kMaxCodes;

// Programs differ in how they write the same pixels.
struct Habits {
  std::size_t blockSize = 255;
  bool addsByte = false;            // a zero at the end
  std::uint32_t limit = kMaxCodes;  // of the number of codes, before they start over
  bool isIrregular = false;         // whether the sizes of the blocks follow in the outline

  static constexpr std::array<std::uint32_t, 3> kLimits = {kMaxCodes, kMaxCodes - 3, kMaxCodes - 1};
  static constexpr std::size_t kSmallestBlock = 248;
  static constexpr std::uint8_t kUnknown = 0xFF;

  std::uint8_t toByte() const {
    const auto limitNumber = static_cast<std::size_t>(std::ranges::find(kLimits, limit) - kLimits.begin());
    return static_cast<std::uint8_t>((255 - blockSize) | std::size_t{addsByte} << 3 | limitNumber << 4 |
                                     std::size_t{isIrregular} << 6);
  }
  static Habits fromByte(std::uint8_t byte) {
    return {.blockSize = 255u - (byte & 7u),
            .addsByte = (byte & 8) != 0,
            .limit = kLimits[std::min<std::size_t>(byte >> 4 & 3, 2)],
            .isIrregular = (byte & 64) != 0};
  }
};

Bytes encodeLzw(ByteView pixels, int bits, const Habits& habits) {
  auto packed = gif::encodeLzw(pixels, bits, habits.limit);
  if (habits.addsByte) packed.push_back(0);
  return packed;
}

/// The rows of an interlaced picture come in four passes. Returns where each one belongs.
std::vector<std::size_t> rowOrder(const GifFrame& frame) {
  struct Pass {
    std::size_t start, step;
  };
  static constexpr std::array<Pass, 4> kInterlaced = {{{0, 8}, {4, 8}, {2, 4}, {1, 2}}};
  static constexpr std::array<Pass, 1> kPlain = {{{0, 1}}};
  std::vector<std::size_t> rows;
  for (const Pass& pass :
       frame.isInterlaced ? std::span<const Pass>(kInterlaced) : std::span<const Pass>(kPlain)) {
    for (std::size_t row = pass.start; row < frame.height; row += pass.step) rows.push_back(row);
  }
  return rows;
}

GifFrame makeFrame(const gif::Image& image) {
  GifFrame frame;
  frame.width = image.width;
  frame.height = image.height;
  frame.isInterlaced = image.interlaced;
  const auto bytes = image.colors;
  for (std::size_t i = 0; i + 3 <= bytes.size(); i += 3)
    frame.palette.push_back(static_cast<std::uint32_t>(bytes[i] << 16 | bytes[i + 1] << 8 | bytes[i + 2]));
  frame.palette.resize(std::size_t{1} << image.lzwMinimumCodeSize);
  if (image.transparent && *image.transparent < frame.palette.size())
    frame.palette[*image.transparent] = GifFrame::kTransparent;
  return frame;
}

bool unpackFrame(gif::Reader& reader, const gif::Image& image, Gif& result) {
  const ByteView before = reader.rest();
  gif::DataSubBlocks blocks;
  if (!reader.readBlocks(blocks)) return false;
  const auto& [sizes, data] = blocks;
  auto frame = makeFrame(image);
  const int bits = image.lzwMinimumCodeSize;
  const auto pixels = gif::decodeLzw(data, image);
  if (!pixels) return false;
  const std::vector<std::size_t> rows = rowOrder(frame);
  frame.colorIndices.resize(pixels->size());
  for (std::size_t i = 0; i < rows.size(); ++i)
    std::copy_n(pixels->begin() + static_cast<std::ptrdiff_t>(i * frame.width), frame.width,
                frame.colorIndices.begin() + static_cast<std::ptrdiff_t>(rows[i] * frame.width));

  // Finds out how the program worked.
  Habits habits;
  if (sizes.size() > 1) habits.blockSize = std::max<std::size_t>(sizes[0], Habits::kSmallestBlock);
  habits.isIrregular =
      data.size() > habits.blockSize * sizes.size() ||
      (sizes.size() > 1 && std::ranges::any_of(sizes.begin(), sizes.end() - 1,
                                               [&](std::uint8_t size) { return size != habits.blockSize; }));
  for (const std::uint32_t limit : Habits::kLimits) {
    habits.limit = limit;
    habits.addsByte = false;
    Bytes again = encodeLzw(*pixels, bits, habits);
    habits.addsByte = again.size() < data.size();
    if (habits.addsByte) again.push_back(0);
    if (again != data) continue;
    result.outline.push_back(habits.toByte());
    if (habits.isIrregular) {
      result.outline.insert(result.outline.end(), sizes.begin(), sizes.end());
      result.outline.push_back(0);
    }
    result.frames.push_back(std::move(frame));
    return true;
  }
  // Then the compressed data has to stay.
  result.outline.push_back(Habits::kUnknown);
  result.outline.insert(result.outline.end(), before.begin(),
                        before.end() - static_cast<std::ptrdiff_t>(reader.rest().size()));
  return true;
}

// In an outline, known frames have a packing policy followed by optional
// block sizes. Unrecognized streams still carry the complete sub-blocks.
template <typename VisitPixels>
void walkOutline(gif::Reader& reader, VisitPixels visitPixels) {
  if (!reader.header(gif::Reader::Signature::kGif8)) return;
  while (const auto image = reader.nextImage()) {
    if (image->width * image->height > kMaxPixels) return;
    const auto byte = reader.take(1);
    if (byte.empty()) return;
    if (byte[0] == Habits::kUnknown) {
      if (!reader.copyBlocks()) return;
      continue;
    }
    const auto habits = Habits::fromByte(byte[0]);
    ByteView sizes;
    if (habits.isIrregular) {
      const auto rest = reader.rest();
      const auto end = std::ranges::find(rest, 0);
      sizes = reader.take(static_cast<std::size_t>(end - rest.begin()));
      reader.take(1);
    }
    visitPixels(makeFrame(*image), image->lzwMinimumCodeSize, habits, sizes);
  }
}

}  // namespace

std::optional<Gif> unpackGif(ByteView file) {
  Gif result;
  gif::Reader reader(file, &result.outline);
  if (!reader.header(gif::Reader::Signature::kGif8)) return std::nullopt;
  while (const auto image = reader.nextImage()) {
    if (image->width * image->height > kMaxPixels || !unpackFrame(reader, *image, result))
      return std::nullopt;
  }
  if (!reader.ended() || !reader.rest().empty()) return std::nullopt;
  return result;
}

Gif readOutline(ByteView& outlines) {
  Gif result;
  gif::Reader reader(outlines);
  walkOutline(reader, [&](GifFrame frame, int, const Habits&, ByteView) {
    result.frames.push_back(std::move(frame));
  });
  if (!reader.ended()) throw std::runtime_error("invalid Mozilla GIF outline");
  const auto prefix = outlines.first(outlines.size() - reader.rest().size());
  result.outline.assign(prefix.begin(), prefix.end());
  outlines = reader.rest();
  return result;
}

Bytes packGif(const Gif& image) {
  Bytes file;
  gif::Reader reader(image.outline, &file);
  auto next = image.frames.begin();
  walkOutline(reader, [&](const GifFrame& frame, int bits, const Habits& habits, ByteView sizes) {
    if (next == image.frames.end() || next->colorIndices.size() != frame.width * frame.height)
      throw std::runtime_error("missing Mozilla GIF pixels");
    Bytes pixels;
    for (const std::size_t row : rowOrder(frame)) {
      const auto start = next->colorIndices.begin() + static_cast<std::ptrdiff_t>(row * frame.width);
      pixels.insert(pixels.end(), start, start + static_cast<std::ptrdiff_t>(frame.width));
    }
    ++next;
    const auto packed = encodeLzw(pixels, bits, habits);
    gif::appendBlocks(file, packed, [&](std::size_t number) {
      return sizes.empty() ? habits.blockSize : std::size_t{sizes[std::min(number, sizes.size() - 1)]};
    });
  });
  return file;
}

}  // namespace silpack::mozilla
