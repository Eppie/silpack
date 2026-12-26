#include "files/mozilla/gif.h"

#include <algorithm>
#include <array>
#include <unordered_map>

namespace silpack::mozilla {
namespace {

constexpr std::array<std::uint8_t, 4> kMagic = {'G', 'I', 'F', '8'};
constexpr std::size_t kFileHeader = 13;
constexpr std::size_t kFrameHeader = 10;
constexpr std::uint8_t kFrameMark = 0x2C;
constexpr std::uint8_t kExtensionMark = 0x21;
constexpr std::uint8_t kPictureControl = 0xF9;  // an extension that says what is transparent
constexpr std::uint8_t kEndMark = 0x3B;
constexpr std::size_t kMaxPixels = std::size_t{1} << 26;

constexpr std::uint32_t kMaxCodes = 4096;
constexpr int kMaxCodeBits = 12;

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

/// Returns nothing if there is something wrong with the data.
std::optional<Bytes> decodeLzw(ByteView data, int bits, std::size_t size) {
  struct Entry {
    std::uint32_t previous;
    std::uint8_t last;
    std::uint8_t first;
  };
  const std::uint32_t clear = 1u << bits;
  std::vector<Entry> entries(clear + 2);
  for (std::uint32_t i = 0; i < clear; ++i)
    entries[i] = {kMaxCodes, static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(i)};
  Bytes pixels;
  std::uint32_t previous = kMaxCodes;
  int width = bits + 1;
  std::uint32_t buffer = 0;
  int buffered = 0;
  for (std::size_t i = 0;;) {
    for (; buffered < width; buffered += 8) {
      if (i == data.size()) return std::nullopt;
      buffer |= std::uint32_t{data[i++]} << buffered;
    }
    const std::uint32_t code = buffer & ((1u << width) - 1);
    buffer >>= width;
    buffered -= width;
    if (code == clear + 1) break;
    if (code == clear) {
      entries.resize(clear + 2);
      width = bits + 1;
      previous = kMaxCodes;
      continue;
    }
    if (code > entries.size() || (code == entries.size() && previous == kMaxCodes)) return std::nullopt;
    if (previous != kMaxCodes && entries.size() < kMaxCodes) {
      const std::uint8_t first = entries[code == entries.size() ? previous : code].first;
      entries.push_back({previous, first, entries[previous].first});
      if (entries.size() == 1u << width && width < kMaxCodeBits) ++width;
    }
    if (code >= entries.size()) return std::nullopt;
    const std::size_t start = pixels.size();
    for (std::uint32_t c = code; c != kMaxCodes; c = entries[c].previous) pixels.push_back(entries[c].last);
    std::reverse(pixels.begin() + static_cast<std::ptrdiff_t>(start), pixels.end());
    if (pixels.size() > size) return std::nullopt;
    previous = code;
  }
  return pixels.size() == size ? std::optional(std::move(pixels)) : std::nullopt;
}

Bytes encodeLzw(ByteView pixels, int bits, const Habits& habits) {
  const std::uint32_t clear = 1u << bits;
  Bytes data;
  std::uint32_t buffer = 0;
  int buffered = 0;
  int width = bits + 1;
  const auto put = [&](std::uint32_t code) {
    buffer |= code << buffered;
    for (buffered += width; buffered >= 8; buffered -= 8) {
      data.push_back(static_cast<std::uint8_t>(buffer));
      buffer >>= 8;
    }
  };
  std::unordered_map<std::uint32_t, std::uint32_t> codes;  // by the code before and the pixel
  std::uint32_t count = clear + 2;
  put(clear);
  std::uint32_t current = kMaxCodes;
  for (const std::uint8_t pixel : pixels) {
    if (current == kMaxCodes) {
      current = pixel;
      continue;
    }
    const std::uint32_t key = current << 8 | pixel;
    if (const auto known = codes.find(key); known != codes.end()) {
      current = known->second;
      continue;
    }
    put(current);
    if (count < habits.limit) {
      codes.emplace(key, count++);
      if (count > 1u << width && width < kMaxCodeBits) ++width;
    } else {
      put(clear);
      codes.clear();
      count = clear + 2;
      width = bits + 1;
    }
    current = pixel;
  }
  if (current != kMaxCodes) {
    put(current);
    if (count++ == 1u << width && width < kMaxCodeBits) ++width;
  }
  put(clear + 1);
  if (buffered > 0) data.push_back(static_cast<std::uint8_t>(buffer));
  if (habits.addsByte) data.push_back(0);
  return data;
}

/// Splits data into blocks, each after a byte with its size. The last block is empty. All others
/// have `blockSize` bytes, unless `sizes` has something else for them.
void addBlocks(ByteView data, std::size_t blockSize, ByteView sizes, Bytes& file) {
  while (!data.empty()) {
    if (!sizes.empty()) {
      blockSize = std::max<std::size_t>(sizes[0], 1);
      sizes = sizes.subspan(1);
    }
    const ByteView block = data.first(std::min(blockSize, data.size()));
    file.push_back(static_cast<std::uint8_t>(block.size()));
    file.insert(file.end(), block.begin(), block.end());
    data = data.subspan(block.size());
  }
  file.push_back(0);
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

// Goes through a file or an outline, and copies all of it but the pixels.
class Walker {
 public:
  explicit Walker(ByteView from) : from_(from) {}

  bool isAtEnd() const { return from_.empty(); }
  ByteView rest() const { return from_; }
  std::uint8_t next() const { return from_.empty() ? 0 : from_[0]; }
  /// Returns nothing if there is not enough left.
  ByteView take(std::size_t count) {
    if (from_.size() < count) return {};
    const ByteView taken = from_.first(count);
    from_ = from_.subspan(count);
    return taken;
  }

 private:
  ByteView from_;
};

std::vector<std::uint32_t> readPalette(ByteView bytes) {
  std::vector<std::uint32_t> palette;
  for (std::size_t i = 0; i + 3 <= bytes.size(); i += 3)
    palette.push_back(static_cast<std::uint32_t>(bytes[i] << 16 | bytes[i + 1] << 8 | bytes[i + 2]));
  return palette;
}

std::size_t paletteSize(std::uint8_t flags) {
  return (flags & 0x80) != 0 ? std::size_t{3} << ((flags & 7) + 1) : 0;
}

/// Goes through the parts of a file. `copy(count)` returns the next bytes, or fewer at the end.
/// `visitPixels(frame, bits)` is called where the pixels are, and returns whether to go on.
template <typename Copy, typename VisitPixels>
bool walk(Walker& walker, Copy copy, VisitPixels visitPixels) {
  const ByteView header = copy(kFileHeader);
  if (header.size() < kFileHeader || !std::ranges::equal(header.first(kMagic.size()), kMagic)) return false;
  const std::size_t sharedSize = paletteSize(header[10]);
  const std::vector<std::uint32_t> sharedPalette = readPalette(copy(sharedSize));
  if (sharedPalette.size() * 3 != sharedSize) return false;
  std::optional<std::uint8_t> transparent;
  for (;;) {
    const std::uint8_t mark = walker.next();
    if (mark == kEndMark) return copy(1).size() == 1;
    if (mark == kExtensionMark) {
      const ByteView start = copy(2);
      if (start.size() < 2) return false;
      for (std::size_t size = walker.next();; size = walker.next()) {
        const ByteView block = copy(size + 1);
        if (block.empty()) return false;
        if (start[1] == kPictureControl && size == 4) {
          transparent.reset();
          if ((block[1] & 1) != 0) transparent = block[4];
        }
        if (size == 0) break;
      }
    } else if (mark == kFrameMark) {
      const ByteView start = copy(kFrameHeader);
      if (start.size() < kFrameHeader) return false;
      GifFrame frame{.width = std::size_t{start[5]} + 256 * start[6],
                     .height = std::size_t{start[7]} + 256 * start[8],
                     .isInterlaced = (start[9] & 0x40) != 0,
                     .palette = sharedPalette,
                     .pixels = {}};
      const std::size_t size = paletteSize(start[9]);
      if (size > 0) frame.palette = readPalette(copy(size));
      const ByteView bits = copy(1);
      if (bits.empty() || bits[0] < 2 || bits[0] > 8 || frame.width * frame.height > kMaxPixels) return false;
      frame.palette.resize(std::size_t{1} << bits[0]);
      if (transparent && *transparent < frame.palette.size())
        frame.palette[*transparent] = GifFrame::kTransparent;
      if (!visitPixels(std::move(frame), bits[0])) return false;
    } else {
      return false;
    }
  }
}

}  // namespace

std::optional<Gif> unpackGif(ByteView file) {
  Gif gif;
  Walker walker(file);
  const auto copy = [&](std::size_t count) {
    const ByteView bytes = walker.take(count);
    gif.outline.insert(gif.outline.end(), bytes.begin(), bytes.end());
    return bytes;
  };
  const bool isGood = walk(walker, copy, [&](GifFrame frame, int bits) {
    Bytes data;
    Bytes sizes;
    const ByteView before = walker.rest();
    for (;;) {
      const ByteView size = walker.take(1);
      if (size.empty()) return false;
      if (size[0] == 0) break;
      const ByteView block = walker.take(size[0]);
      if (block.empty()) return false;
      sizes.push_back(size[0]);
      data.insert(data.end(), block.begin(), block.end());
    }
    const auto pixels = decodeLzw(data, bits, frame.width * frame.height);
    if (!pixels) return false;
    const std::vector<std::size_t> rows = rowOrder(frame);
    frame.pixels.resize(pixels->size());
    for (std::size_t i = 0; i < rows.size(); ++i)
      std::copy_n(pixels->begin() + static_cast<std::ptrdiff_t>(i * frame.width), frame.width,
                  frame.pixels.begin() + static_cast<std::ptrdiff_t>(rows[i] * frame.width));

    // Finds out how the program worked.
    Habits habits;
    if (sizes.size() > 1) habits.blockSize = std::max<std::size_t>(sizes[0], Habits::kSmallestBlock);
    habits.isIrregular =
        data.size() > habits.blockSize * sizes.size() ||
        (sizes.size() > 1 && std::ranges::any_of(sizes.begin(), sizes.end() - 1, [&](std::uint8_t size) {
           return size != habits.blockSize;
         }));
    for (const std::uint32_t limit : Habits::kLimits) {
      habits.limit = limit;
      habits.addsByte = false;
      Bytes again = encodeLzw(*pixels, bits, habits);
      habits.addsByte = again.size() < data.size();
      if (habits.addsByte) again.push_back(0);
      if (again != data) continue;
      gif.outline.push_back(habits.toByte());
      if (habits.isIrregular) {
        gif.outline.insert(gif.outline.end(), sizes.begin(), sizes.end());
        gif.outline.push_back(0);
      }
      gif.frames.push_back(std::move(frame));
      return true;
    }
    // Then the compressed data has to stay.
    gif.outline.push_back(Habits::kUnknown);
    gif.outline.insert(gif.outline.end(), before.begin(),
                       before.end() - static_cast<std::ptrdiff_t>(walker.rest().size()));
    return true;
  });
  return isGood && walker.isAtEnd() ? std::optional(std::move(gif)) : std::nullopt;
}

namespace {

/// Goes through an outline. `visitPixels(frame, bits, habits, sizes)` is called for each frame that is
/// without its pixels, and `copy` gets all bytes that belong to the file.
template <typename Copy, typename VisitPixels>
void walkOutline(Walker& walker, Copy copy, VisitPixels visitPixels) {
  walk(walker, copy, [&](GifFrame frame, int bits) {
    const ByteView habits = walker.take(1);
    if (habits.empty()) return false;
    if (habits[0] != Habits::kUnknown) {
      const Habits known = Habits::fromByte(habits[0]);
      Bytes sizes;
      while (known.isIrregular && walker.next() != 0) sizes.push_back(walker.take(1)[0]);
      if (known.isIrregular) walker.take(1);
      visitPixels(std::move(frame), bits, known, sizes);
      return true;
    }
    while (walker.next() != 0) copy(std::size_t{walker.next()} + 1);
    return copy(1).size() == 1;
  });
}

}  // namespace

Gif readOutline(ByteView& outlines) {
  Gif gif;
  Walker walker(outlines);
  walkOutline(
      walker, [&](std::size_t count) { return walker.take(count); },
      [&](GifFrame frame, int, const Habits&, ByteView) { gif.frames.push_back(std::move(frame)); });
  const std::size_t size = outlines.size() - walker.rest().size();
  gif.outline.assign(outlines.begin(), outlines.begin() + static_cast<std::ptrdiff_t>(size));
  outlines = outlines.subspan(size);
  return gif;
}

Bytes packGif(const Gif& gif) {
  Bytes file;
  Walker walker(gif.outline);
  auto next = gif.frames.begin();
  const auto copy = [&](std::size_t count) {
    const ByteView bytes = walker.take(count);
    file.insert(file.end(), bytes.begin(), bytes.end());
    return bytes;
  };
  walkOutline(walker, copy, [&](const GifFrame& frame, int bits, const Habits& habits, ByteView sizes) {
    Bytes pixels;
    for (const std::size_t row : rowOrder(frame)) {
      const auto start = next->pixels.begin() + static_cast<std::ptrdiff_t>(row * frame.width);
      pixels.insert(pixels.end(), start, start + static_cast<std::ptrdiff_t>(frame.width));
    }
    ++next;
    addBlocks(encodeLzw(pixels, bits, habits), habits.blockSize, sizes, file);
  });
  return file;
}

}  // namespace silpack::mozilla
