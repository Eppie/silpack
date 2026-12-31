#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

#include "core/array.h"
#include "core/bytes.h"

// Most pictures of the book are screenshots, all made in the same way. The sharp screenshot
// was put on a white page, in a box of thin black lines, and the page was scaled down: each
// pixel of the picture is the average of 4 by 4 samples of the page. That made hundreds of
// shades out of a few, and letters that no longer look the same every time. So it takes
// less to store the screenshot, and to scale it down again.
namespace silpack::samba {

struct Screenshot {
  static constexpr std::size_t kSamplesPerPixel = 4;

  // Where the samples are, in one direction.
  struct Axis {
    static constexpr std::uint32_t kUnit = 1000000;  // one pixel of the screenshot

    std::uint32_t offset = 0;    // of the first sample
    std::uint32_t step = 0;      // from one sample to the next
    std::uint32_t boxStart = 0;  // the first sample in each of the two lines of the box
    std::uint32_t boxEnd = 0;

    // What a sample shows when it is not in the screenshot.
    static constexpr int kLine = -1;
    static constexpr int kPage = -2;
    /// The row or column of the screenshot that each sample shows. The picture has `pictureSize`
    /// pixels in this direction.
    Array<int> samples(std::size_t pictureSize) const;
  };
  Axis across;
  Axis down;

  Bytes palette;  // its shades of gray
  std::size_t width = 0;
  std::size_t height = 0;
  Bytes pixels;  // positions in the palette, row by row

  /// Sets the size to what the samples of a picture of this size show.
  void resizeFor(std::size_t pictureWidth, std::size_t pictureHeight,
                 std::size_t limit = std::numeric_limits<std::size_t>::max());
  bool hasSizeFor(std::size_t pictureWidth, std::size_t pictureHeight) const;

  std::uint8_t shadeAt(int row, int column) const {
    return palette[pixels[static_cast<std::size_t>(row) * width + static_cast<std::size_t>(column)]];
  }
};

/// Scales the screenshot down to a picture of this size, and returns its shades.
Bytes render(const Screenshot& screenshot, std::size_t width, std::size_t height);

/// The average of four numbers with this sum.
constexpr int averageOfFour(int sum) { return (sum + 2) / 4; }

}  // namespace silpack::samba
