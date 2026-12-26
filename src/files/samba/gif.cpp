#include "files/samba/gif.h"

#include <algorithm>
#include <bit>
#include <utility>

namespace silpack::samba {
namespace {

constexpr int kMaxCodeBits = 12;
constexpr std::size_t kMaxCodes = std::size_t{1} << kMaxCodeBits;

constexpr std::size_t kHeaderSize = 13;
constexpr std::size_t kDescriptorSize = 10;
constexpr std::uint8_t kExtension = 0x21;
constexpr std::uint8_t kPicture = 0x2C;
constexpr std::uint8_t kEnd = 0x3B;

// The codes that do not stand for a phrase, and the sizes that follow from them.
struct CodeRules {
  explicit CodeRules(int pixelBits) : clear(1u << pixelBits), end(clear + 1), firstNew(clear + 2) {}

  /// Phrases are added until the table is full. Then it is cleared.
  bool isFull(std::size_t codesSinceClear) const { return firstNew + codesSinceClear > kMaxCodes; }
  /// The size in bits of the next code.
  int width(std::size_t codesSinceClear) const {
    const std::size_t known = firstNew + (codesSinceClear > 0 ? codesSinceClear - 1 : 0);
    return std::min(std::bit_width(known), kMaxCodeBits);
  }

  std::uint32_t clear, end, firstNew;
};

class PhraseTable {
 public:
  explicit PhraseTable(CodeRules rules) : rules_(rules), longer_(kMaxCodes * 256) {}

  struct Phrase {
    std::uint32_t code = 0;
    std::uint32_t length = 0;
  };

  void clear() {
    std::fill(longer_.begin(), longer_.end(), std::uint16_t{0});
    next_ = rules_.firstNew;
  }

  /// The longest known phrase at the start of `pixels`, which may not be empty.
  Phrase longest(ByteView pixels) const {
    Phrase phrase{pixels[0], 1};
    while (phrase.length < pixels.size()) {
      const std::uint16_t longer = longer_[phrase.code * 256 + pixels[phrase.length]];
      if (longer == 0) break;
      phrase = {longer, phrase.length + 1};
    }
    return phrase;
  }

  /// Adds the phrase that is one pixel longer than `phrase`, if there is room. It may replace
  /// one that is the same: that was an exception, and the other program forgot about it.
  void extend(Phrase phrase, std::uint8_t pixel) {
    if (next_ == kMaxCodes) return;
    longer_[phrase.code * 256 + pixel] = static_cast<std::uint16_t>(next_++);
  }

 private:
  CodeRules rules_;
  std::vector<std::uint16_t> longer_;  // by code and next pixel; 0 means none
  std::uint32_t next_ = 0;
};

/// Goes through the pixels code by code, and calls `emit` with each code and its width.
/// `choose` gets the length of the phrase that the standard way calls for, or 0 for
/// clearing the table, and returns the length to use.
template <typename Choose, typename Emit>
void packPixels(const GifPicture& picture, const Choose& choose, const Emit& emit) {
  const CodeRules rules(picture.pixelBits);
  PhraseTable table(rules);
  table.clear();
  emit(rules.clear, picture.pixelBits + 1);
  std::size_t sinceClear = 0;
  std::uint32_t step = 0;
  for (ByteView left = picture.pixels; !left.empty(); ++step) {
    PhraseTable::Phrase phrase = table.longest(left);
    const std::uint32_t length = choose(step, rules.isFull(sinceClear) ? 0 : phrase.length);
    if (length == 0) {
      emit(rules.clear, rules.width(sinceClear));
      table.clear();
      sinceClear = 0;
      continue;
    }
    if (length < phrase.length) phrase = table.longest(left.first(length));
    emit(phrase.code, rules.width(sinceClear++));
    left = left.subspan(phrase.length);
    if (!left.empty()) table.extend(phrase, left.front());
  }
  emit(rules.end, rules.width(sinceClear));
}

/// Reads the pixels, and finds the exceptions. Returns whether it worked.
bool unpackPixels(ByteView packed, GifPicture& picture) {
  const CodeRules rules(picture.pixelBits);
  // Each phrase is an earlier one and a pixel. It occurs in the pixels, so remember where.
  struct Place {
    std::size_t position, length;
  };
  std::vector<Place> places;
  std::vector<std::uint32_t> phraseLengths;  // of each code, or 0 for a clear
  std::size_t sinceClear = 0;
  std::size_t bit = 0;
  Bytes& pixels = picture.pixels;
  for (bool ended = false; !ended;) {
    const int width = phraseLengths.empty() ? picture.pixelBits + 1 : rules.width(sinceClear);
    if (bit + static_cast<std::size_t>(width) > packed.size() * 8) return false;
    std::uint32_t code = 0;
    for (int i = 0; i < width; ++i, ++bit) code |= (packed[bit / 8] >> (bit % 8) & 1u) << i;
    if (phraseLengths.empty() && code != rules.clear) return false;
    if (code == rules.clear) {
      places.clear();
      sinceClear = 0;
      phraseLengths.push_back(0);
    } else if (code == rules.end) {
      ended = true;
    } else {
      const std::size_t position = pixels.size();
      std::size_t length = 1;
      if (code < rules.clear) {
        pixels.push_back(static_cast<std::uint8_t>(code));
      } else {
        // The phrase of a code is that of the code before and the first pixel after it, which
        // may be our own first one.
        if (code - rules.firstNew >= places.size()) return false;
        const Place place = places[code - rules.firstNew];
        length = place.length;
        for (std::size_t i = 0; i < length; ++i) pixels.push_back(pixels[place.position + i]);
      }
      if (rules.firstNew + places.size() < kMaxCodes) places.push_back({position, length + 1});
      ++sinceClear;
      phraseLengths.push_back(static_cast<std::uint32_t>(length));
    }
  }
  if (pixels.size() != picture.width * picture.height || pixels.empty()) return false;
  picture.spareBytes = static_cast<std::uint32_t>(packed.size() - (bit + 7) / 8);

  const auto choose = [&](std::uint32_t step, std::uint32_t expected) {
    const std::uint32_t length = step + 1 < phraseLengths.size() ? phraseLengths[step + 1] : expected;
    if (length != expected) picture.exceptions.push_back({step, length});
    return length;
  };
  packPixels(picture, choose, [](std::uint32_t, int) {});
  return true;
}

Bytes packPicture(const GifPicture& picture) {
  Bytes packed;
  std::uint32_t bits = 0;
  int bitCount = 0;
  auto exception = picture.exceptions.begin();
  const auto choose = [&](std::uint32_t step, std::uint32_t expected) {
    const bool isException = exception != picture.exceptions.end() && exception->step == step;
    return isException ? (exception++)->length : expected;
  };
  packPixels(picture, choose, [&](std::uint32_t code, int width) {
    bits |= code << bitCount;
    for (bitCount += width; bitCount >= 8; bitCount -= 8, bits >>= 8) {
      packed.push_back(static_cast<std::uint8_t>(bits));
    }
  });
  if (bitCount > 0) packed.push_back(static_cast<std::uint8_t>(bits));
  packed.resize(packed.size() + picture.spareBytes);

  Bytes blocks;
  auto odd = picture.oddBlocks.begin();
  std::uint32_t number = 0;
  for (ByteView left = packed; !left.empty(); ++number) {
    const bool isOdd = odd != picture.oddBlocks.end() && odd->number == number;
    const std::size_t size = std::min<std::size_t>(left.size(), isOdd ? (odd++)->size : picture.blockSize);
    blocks.push_back(static_cast<std::uint8_t>(size));
    blocks.insert(blocks.end(), left.begin(), left.begin() + static_cast<std::ptrdiff_t>(size));
    left = left.subspan(size);
  }
  blocks.push_back(0);
  return blocks;
}

// Goes through a GIF file. The packed pixels are left out if it is only a frame.
class GifReader {
 public:
  GifReader(ByteView input, bool frameOnly) : input_(input), frameOnly_(frameOnly) {}

  /// Returns nothing if the input is not a GIF.
  std::optional<Gif> read() {
    if (!skip(kHeaderSize) || input_[0] != 'G' || input_[1] != 'I' || input_[2] != 'F') return std::nullopt;
    const Bytes sharedColors = readColors(input_[10]);
    while (position_ < input_.size()) {
      const std::uint8_t kind = input_[position_];
      if (kind == kEnd) {
        keep(1);
        return gif_;
      }
      if (kind == kExtension) {
        if (!skip(2) || !readBlocks()) return std::nullopt;
        keep(0);
      } else if (kind == kPicture) {
        if (!readPicture(sharedColors)) return std::nullopt;
      } else {
        return std::nullopt;
      }
    }
    return std::nullopt;
  }

 private:
  bool skip(std::size_t count) {
    if (count > input_.size() - position_) return false;
    position_ += count;
    return true;
  }

  /// Everything up to `more` bytes from here is part of the frame.
  void keep(std::size_t more) {
    position_ += more;
    gif_.frame.insert(gif_.frame.end(), input_.begin() + static_cast<std::ptrdiff_t>(kept_),
                      input_.begin() + static_cast<std::ptrdiff_t>(position_));
    kept_ = position_;
  }

  Bytes readColors(std::uint8_t flags) {
    if (!(flags & 0x80)) return {};
    const std::size_t start = position_;
    if (!skip(std::size_t{6} << (flags & 7))) return {};
    const ByteView colors = input_.subspan(start, position_ - start);
    return {colors.begin(), colors.end()};
  }

  /// A series of blocks that each start with their size, up to an empty one.
  std::optional<Bytes> readBlocks(std::vector<std::uint32_t>* sizes = nullptr) {
    Bytes content;
    while (position_ < input_.size()) {
      const std::size_t size = input_[position_++];
      if (size == 0) return content;
      if (sizes) sizes->push_back(static_cast<std::uint32_t>(size));
      if (!skip(size)) return std::nullopt;
      const ByteView block = input_.subspan(position_ - size, size);
      content.insert(content.end(), block.begin(), block.end());
    }
    return std::nullopt;
  }

  bool readPicture(const Bytes& sharedColors) {
    const std::size_t start = position_;
    if (!skip(kDescriptorSize)) return false;
    const auto number = [&](std::size_t at) -> std::size_t {
      return input_[start + at] | std::size_t{input_[start + at + 1]} << 8;
    };
    GifPicture picture;
    picture.width = number(5);
    picture.height = number(7);
    picture.colors = readColors(input_[start + 9]);
    if (picture.colors.empty()) picture.colors = sharedColors;
    if (position_ == input_.size()) return false;
    picture.pixelBits = input_[position_];
    if (picture.pixelBits < 2 || picture.pixelBits > 8) return false;
    keep(1);
    picture.place = gif_.frame.size();

    if (!frameOnly_) {
      std::vector<std::uint32_t> sizes;
      const auto packed = readBlocks(&sizes);
      if (!packed) return false;
      if (sizes.size() > 1) picture.blockSize = sizes[0];
      for (std::uint32_t i = 0; i + 1 < sizes.size(); ++i) {
        if (sizes[i] != picture.blockSize) picture.oddBlocks.push_back({i, sizes[i]});
      }
      if (!unpackPixels(*packed, picture)) return false;
      kept_ = position_;
    }
    gif_.pictures.push_back(std::move(picture));
    return true;
  }

  ByteView input_;
  bool frameOnly_;
  std::size_t position_ = 0;
  std::size_t kept_ = 0;
  Gif gif_;
};

}  // namespace

std::optional<Gif> unpackGif(ByteView file) {
  auto gif = GifReader(file, false).read();
  if (!gif || !std::ranges::equal(packGif(*gif), file)) return std::nullopt;
  return gif;
}

std::optional<Gif> readGifFrame(ByteView input) { return GifReader(input, true).read(); }

Bytes packGif(const Gif& gif) {
  Bytes file;
  auto next = gif.frame.begin();
  const auto addFrameUpTo = [&](std::vector<std::uint8_t>::const_iterator end) {
    file.insert(file.end(), next, end);
    next = end;
  };
  for (const GifPicture& picture : gif.pictures) {
    addFrameUpTo(gif.frame.begin() + static_cast<std::ptrdiff_t>(picture.place));
    const Bytes packed = packPicture(picture);
    file.insert(file.end(), packed.begin(), packed.end());
  }
  addFrameUpTo(gif.frame.end());
  return file;
}

}  // namespace silpack::samba
