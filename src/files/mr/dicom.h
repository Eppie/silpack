#pragma once

#include <cstddef>
#include <optional>

#include "core/bytes.h"
#include "files/mr/scanner.h"

namespace silpack::mr {

// What the header of a DICOM file says about its images.
struct ImageLayout {
  // Rows, columns and bit depth each need ten bytes, then the pixel element header.
  static constexpr std::size_t kMinHeaderSize = 3 * 10 + 8;

  std::size_t start = 0;  // the size of everything before the pixels
  std::size_t width = 0;
  std::size_t height = 0;
  Placement placement;
};

/// Reads the header of a DICOM file. Returns nothing if this is not such a file, or if its images
/// are of a kind that SliceCoder is not made for.
std::optional<ImageLayout> readHeader(ByteView input);

}  // namespace silpack::mr
