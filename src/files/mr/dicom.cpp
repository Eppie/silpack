#include "files/mr/dicom.h"

#include <cstdint>

namespace silpack::mr {
namespace {

constexpr std::uint32_t kRows = 0x00280010;
constexpr std::uint32_t kColumns = 0x00280011;
constexpr std::uint32_t kBitsPerPixel = 0x00280100;
constexpr std::uint32_t kPixels = 0x7FE00010;

constexpr std::size_t kMinSide = 32;
constexpr std::size_t kMaxSide = 1024;

std::uint32_t readNumber(ByteView input, std::size_t at, std::size_t bytes) {
  std::uint32_t value = 0;
  for (std::size_t i = bytes; i-- > 0;) value = value << 8 | input[at + i];
  return value;
}

}  // namespace

// The header is a series of elements. Each has a tag of two numbers, a size, and a value.
std::optional<ImageLayout> readHeader(ByteView input) {
  ImageLayout layout;
  std::size_t bitsPerPixel = 0;
  std::size_t at = 0;
  while (at + 8 <= input.size()) {
    const std::uint32_t tag = readNumber(input, at, 2) << 16 | readNumber(input, at + 2, 2);
    const std::size_t size = readNumber(input, at + 4, 4);
    at += 8;
    if (tag == kPixels) {
      layout.start = at;
      const bool isSuitable = bitsPerPixel == 16 && layout.width >= kMinSide && layout.width <= kMaxSide &&
                              layout.height >= kMinSide && layout.height <= kMaxSide;
      return isSuitable ? std::optional(layout) : std::nullopt;
    }
    if (size > input.size() - at) return std::nullopt;
    if (size == 2) {
      const std::uint32_t value = readNumber(input, at, 2);
      if (tag == kRows) layout.height = value;
      if (tag == kColumns) layout.width = value;
      if (tag == kBitsPerPixel) bitsPerPixel = value;
    }
    at += size;
  }
  return std::nullopt;
}

}  // namespace silpack::mr
