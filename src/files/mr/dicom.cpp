#include "files/mr/dicom.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace silpack::mr {
namespace {

constexpr std::uint32_t kSliceDistance = 0x00180088;
constexpr std::uint32_t kPosition = 0x00200032;
constexpr std::uint32_t kOrientation = 0x00200037;
constexpr std::uint32_t kPixelDistance = 0x00280030;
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

/// Reads numbers such as "0.5\\-12.25".
std::vector<double> readDecimals(ByteView text) {
  std::vector<double> numbers;
  double digits = 0.0;
  double scale = 0.0;  // of the next digit after the point, or 0 before it
  double sign = 1.0;
  const auto finish = [&] {
    numbers.push_back(sign * digits / (scale == 0.0 ? 1.0 : scale));
    digits = scale = 0.0;
    sign = 1.0;
  };
  for (const std::uint8_t c : text) {
    if (c == '\\') finish();
    if (c == '-') sign = -1.0;
    if (c == '.') scale = 1.0;
    if (c >= '0' && c <= '9') {
      digits = digits * 10.0 + (c - '0');
      scale *= 10.0;
    }
  }
  finish();
  return numbers;
}

bool isSensible(const Placement& placement) {
  const auto isNear = [](const Placement::Point& p) { return std::abs(p.y) < 10.0 && std::abs(p.z) < 10.0; };
  return isNear(placement.top) && isNear(placement.down) && isNear(placement.next);
}

// Lengths and directions in the header. The scan goes from the head to the feet.
struct Geometry {
  std::vector<double> position;
  std::vector<double> orientation;  // the directions to the right and down
  std::vector<double> pixelDistance;
  std::vector<double> sliceDistance;

  Placement placement(std::size_t width, std::size_t height) const {
    if (position.size() != 3 || orientation.size() != 6 || pixelDistance.empty()) return {};
    const double unit = pixelDistance[0] * static_cast<double>(width) / 2.0;
    const double y = orientation[4];
    const double z = orientation[5];
    const double length = pixelDistance[0] * static_cast<double>(height) / unit;
    const double step = sliceDistance.empty() ? 0.0 : sliceDistance[0] / unit;
    const Placement placement = {.top = {position[1] / unit, position[2] / unit},
                                 .down = {y * length, z * length},
                                 .next = {z * step, -y * step}};
    return isSensible(placement) ? placement : Placement{};
  }
};

}  // namespace

// The header is a series of elements. Each has a tag of two numbers, a size, and a value.
std::optional<ImageLayout> readHeader(ByteView input) {
  if (input.size() < ImageLayout::kMinHeaderSize) return std::nullopt;
  ImageLayout layout;
  Geometry geometry;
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
      if (!isSuitable) return std::nullopt;
      layout.placement = geometry.placement(layout.width, layout.height);
      return layout;
    }
    if (size > input.size() - at) return std::nullopt;
    if (size == 2) {
      const std::uint32_t value = readNumber(input, at, 2);
      if (tag == kRows) layout.height = value;
      if (tag == kColumns) layout.width = value;
      if (tag == kBitsPerPixel) bitsPerPixel = value;
    }
    const ByteView value = input.subspan(at, size);
    if (tag == kPosition) geometry.position = readDecimals(value);
    if (tag == kOrientation) geometry.orientation = readDecimals(value);
    if (tag == kPixelDistance) geometry.pixelDistance = readDecimals(value);
    if (tag == kSliceDistance) geometry.sliceDistance = readDecimals(value);
    at += size;
  }
  return std::nullopt;
}

}  // namespace silpack::mr
