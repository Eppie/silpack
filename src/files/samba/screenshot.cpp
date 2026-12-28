#include "files/samba/screenshot.h"

#include <algorithm>
#include <stdexcept>

namespace silpack::samba {
namespace {

constexpr std::uint32_t kLineSamples = 3;  // how thick the lines of the box are
constexpr int kBlack = 0;
constexpr int kWhite = 255;

/// How many rows or columns it takes for these samples.
std::size_t sizeFor(const std::vector<int>& samples) {
  return samples.empty() ? 0 : static_cast<std::size_t>(std::max(std::ranges::max(samples), -1) + 1);
}

}  // namespace

std::vector<int> Screenshot::Axis::samples(std::size_t pictureSize) const {
  std::vector<int> shown(pictureSize * kSamplesPerPixel);
  for (std::size_t i = 0; i < shown.size(); ++i) {
    if (i < boxStart || i >= boxEnd + kLineSamples) {
      shown[i] = kPage;
    } else if (i < boxStart + kLineSamples || i >= boxEnd) {
      shown[i] = kLine;
    } else {
      shown[i] = static_cast<int>((offset + std::uint64_t{i} * step) / kUnit);
    }
  }
  return shown;
}

void Screenshot::resizeFor(std::size_t pictureWidth, std::size_t pictureHeight, std::size_t limit) {
  width = sizeFor(across.samples(pictureWidth));
  height = sizeFor(down.samples(pictureHeight));
  if (height && width > limit / height) throw std::runtime_error("Samba screenshot too large");
  pixels.assign(width * height, 0);
}

bool Screenshot::hasSizeFor(std::size_t pictureWidth, std::size_t pictureHeight) const {
  return width == sizeFor(across.samples(pictureWidth)) && height == sizeFor(down.samples(pictureHeight));
}

Bytes render(const Screenshot& screenshot, std::size_t width, std::size_t height) {
  constexpr std::size_t kSamples = Screenshot::kSamplesPerPixel;
  const std::vector<int> columns = screenshot.across.samples(width);
  const std::vector<int> rows = screenshot.down.samples(height);
  const auto shadeAt = [&](int row, int column) -> int {
    if (row == Screenshot::Axis::kPage || column == Screenshot::Axis::kPage) return kWhite;
    if (row == Screenshot::Axis::kLine || column == Screenshot::Axis::kLine) return kBlack;
    return screenshot.shadeAt(row, column);
  };

  Bytes picture;
  picture.reserve(width * height);
  for (std::size_t y = 0; y < height; ++y) {
    for (std::size_t x = 0; x < width; ++x) {
      int sum = 0;
      for (std::size_t i = 0; i < kSamples; ++i) {
        int ofColumn = 0;
        for (std::size_t j = 0; j < kSamples; ++j) ofColumn += shadeAt(rows[y * kSamples + j], columns[x * kSamples + i]);
        sum += averageOfFour(ofColumn);
      }
      picture.push_back(static_cast<std::uint8_t>(averageOfFour(sum)));
    }
  }
  return picture;
}

}  // namespace silpack::samba
