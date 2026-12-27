#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "files/mr/scanner.h"
#include "files/mr/slice.h"

namespace silpack::mr {

// An image as the scanner would make it of almost nothing: there is noise, and sometimes a faint
// signal. Any number of them can be made to practice on.
struct SimulatedScan {
  static constexpr std::size_t kSide = Scanner::kSide;

  Slice image{kSide, kSide};
  std::vector<Origin> origins = std::vector<Origin>(kSide * kSide);  // of all pixels, row by row
};

/// Makes an image for one slice of a scan. Different seeds give different noise.
void simulateScan(const Scanner& scanner, std::size_t slice, std::uint64_t seed, SimulatedScan& scan);

}  // namespace silpack::mr
