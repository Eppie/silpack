#include "core/gif/gif.h"

#include <bit>
#include <unordered_map>

#include "core/little_endian.h"

namespace silpack::gif {
namespace {

constexpr std::uint8_t kExtension = 0x21, kImage = 0x2C, kTrailer = 0x3B;
constexpr std::uint8_t kGraphicControlExtension = 0xF9;

std::size_t colorTableBytes(std::uint8_t flags) {
  return (flags & 0x80) != 0 ? std::size_t{6} << (flags & 7) : 0;
}

}  // namespace

ByteView Reader::take(std::size_t count) {
  if (count > input_.size()) return {};
  const auto bytes = input_.first(count);
  input_ = input_.subspan(count);
  return bytes;
}

ByteView Reader::copy(std::size_t count) {
  const auto bytes = take(count);
  if (output_ && !bytes.empty()) output_->insert(output_->end(), bytes.begin(), bytes.end());
  return bytes;
}

bool Reader::header(Signature signature) {
  const auto bytes = copy(13);
  if (bytes.empty() || bytes[0] != 'G' || bytes[1] != 'I' || bytes[2] != 'F') return false;
  if (signature == Signature::kGif8 && bytes[3] != '8') return false;
  const auto size = colorTableBytes(bytes[10]);
  globalColorTable_ = copy(size);
  return signature == Signature::kGif || globalColorTable_.size() == size;
}

bool Reader::transferBlocks(DataSubBlocks* blocks, bool control) {
  while (!input_.empty()) {
    const std::uint8_t size = input_.front();
    const auto block = blocks ? take(size + 1u) : copy(size + 1u);
    if (block.empty()) return false;
    if (!size) return true;
    if (blocks) {
      blocks->sizes.push_back(size);
      blocks->data.insert(blocks->data.end(), block.begin() + 1, block.end());
    } else if (control && size == 4) {
      transparent_.reset();
      if (block[1] & 1) transparent_ = block[4];
    }
  }
  return false;
}

std::optional<Image> Reader::nextImage() {
  while (!input_.empty() && !ended_) {
    const auto mark = input_.front();
    if (mark == kTrailer) {
      copy(1);
      ended_ = true;
      break;
    }
    if (mark == kExtension) {
      const auto extension = copy(2);
      if (extension.empty() || !transferBlocks(nullptr, extension[1] == kGraphicControlExtension)) break;
      continue;
    }
    if (mark != kImage) break;
    const auto descriptor = copy(10);
    if (descriptor.empty()) break;
    const auto flags = descriptor[9];
    const auto local = copy(colorTableBytes(flags));
    const auto bits = copy(1);
    if (bits.empty() || bits[0] < 2 || bits[0] > 8) break;
    return Image{readLe16(descriptor, 5),
                 readLe16(descriptor, 7),
                 (flags & 0x40) != 0,
                 local.empty() ? globalColorTable_ : local,
                 transparent_,
                 bits[0]};
  }
  return std::nullopt;
}

namespace {

struct LzwCodes {
  explicit LzwCodes(int bits) : clear(1u << bits), end(clear + 1), firstNew(clear + 2) {}

  // The first phrase has no predecessor. Each subsequent phrase adds a
  // code until all twelve bits are in use.
  int width(std::size_t phrases) const {
    const auto known = firstNew + (phrases ? phrases - 1 : 0);
    return std::min(static_cast<int>(std::bit_width(known)), 12);
  }

  std::uint32_t clear, end, firstNew;
};

// At each step choose the usual phrase length or an exception. The same
// traversal compares a file's choices with ours and replays them later.
template <typename Choose, typename Emit>
void encode(ByteView pixels, int bits, std::uint32_t limit, Choose choose, Emit emit) {
  const LzwCodes codes(bits);
  std::unordered_map<std::uint32_t, std::uint32_t> longer;
  std::uint32_t next = codes.firstNew;
  emit(codes.clear, bits + 1);
  std::size_t phrases = 0;
  for (std::uint32_t step = 0; !pixels.empty(); ++step) {
    std::uint32_t code = pixels.front(), length = 1;
    const auto extend = [&](std::size_t end) {
      while (length < end) {
        const auto found = longer.find(code << 8 | pixels[length]);
        if (found == longer.end()) break;
        code = found->second;
        ++length;
      }
    };
    extend(pixels.size());
    const auto chosen = choose(step, codes.firstNew + phrases > limit ? 0u : length);
    if (chosen == 0) {
      emit(codes.clear, codes.width(phrases));
      longer.clear();
      next = codes.firstNew;
      phrases = 0;
      continue;
    }
    if (chosen < length) {
      code = pixels.front();
      length = 1;
      extend(chosen);
    }
    emit(code, codes.width(phrases++));
    pixels = pixels.subspan(length);
    // A nonstandard phrase can replace an existing entry with the same key.
    if (!pixels.empty() && next < limit) longer[code << 8 | pixels.front()] = next++;
  }
  emit(codes.end, codes.width(phrases));
}

}  // namespace

std::optional<Bytes> decodeLzw(ByteView packed, const Image& image, LzwTrace* trace) {
  const LzwCodes codes(image.lzwMinimumCodeSize);
  const auto expected = image.width * image.height;
  // An entry is the preceding phrase and the pixel after it. Copy from
  // the decoded output, allowing that last pixel to overlap the new phrase.
  struct Place {
    std::size_t start, length;
  };
  std::vector<Place> places;
  std::vector<std::uint32_t> lengths;
  Bytes pixels;
  std::size_t phrases = 0, position = 0;
  std::uint32_t buffer = 0;
  int buffered = 0;
  for (;;) {
    const int width = codes.width(phrases);
    while (buffered < width) {
      if (position == packed.size()) return std::nullopt;
      buffer |= std::uint32_t{packed[position++]} << buffered;
      buffered += 8;
    }
    const auto code = buffer & ((1u << width) - 1);
    buffer >>= width;
    buffered -= width;
    if (trace && lengths.empty() && code != codes.clear) return std::nullopt;
    if (code == codes.end) break;
    if (code == codes.clear) {
      places.clear();
      phrases = 0;
      if (trace) lengths.push_back(0);
      continue;
    }
    const std::size_t start = pixels.size();
    if (code < codes.clear) {
      pixels.push_back(static_cast<std::uint8_t>(code));
    } else {
      if (code - codes.firstNew >= places.size()) return std::nullopt;
      const auto place = places[code - codes.firstNew];
      for (std::size_t i = 0; i < place.length; ++i) pixels.push_back(pixels[place.start + i]);
    }
    if (pixels.size() > expected) return std::nullopt;
    const std::size_t length = pixels.size() - start;
    if (codes.firstNew + places.size() < kMaxCodes) places.push_back({start, length + 1});
    ++phrases;
    if (trace) lengths.push_back(static_cast<std::uint32_t>(length));
  }
  if (pixels.size() != expected) return std::nullopt;
  if (trace) {
    trace->spareBytes = static_cast<std::uint32_t>(packed.size() - position);
    trace->exceptions.clear();
    const auto compare = [&](std::uint32_t step, std::uint32_t usual) {
      const auto length = step + 1 < lengths.size() ? lengths[step + 1] : usual;
      if (length != usual) trace->exceptions.push_back({step, length});
      return length;
    };
    encode(pixels, image.lzwMinimumCodeSize, kMaxCodes, compare, [](std::uint32_t, int) {});
  }
  return pixels;
}

Bytes encodeLzw(ByteView pixels, int lzwMinimumCodeSize, std::uint32_t limit,
                std::span<const LzwException> exceptions) {
  const auto choose = [&](std::uint32_t step, std::uint32_t usual) {
    if (exceptions.empty() || exceptions.front().step != step) return usual;
    const auto length = exceptions.front().length;
    exceptions = exceptions.subspan(1);
    return length;
  };
  Bytes packed;
  std::uint32_t buffer = 0;
  int buffered = 0;
  encode(pixels, lzwMinimumCodeSize, limit, choose, [&](std::uint32_t code, int width) {
    buffer |= code << buffered;
    for (buffered += width; buffered >= 8; buffered -= 8, buffer >>= 8)
      packed.push_back(static_cast<std::uint8_t>(buffer));
  });
  if (buffered > 0) packed.push_back(static_cast<std::uint8_t>(buffer));
  return packed;
}

}  // namespace silpack::gif
