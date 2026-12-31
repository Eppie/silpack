#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/bytes.h"
#include "files/samba/screenshot.h"

namespace silpack::samba {

// Works out the pixels of a screenshot from the picture that was made from it, given where the
// samples are and which shades there are. Only the compressor needs this, so it may take its
// time and be wrong.
//
// It goes down the screenshot, always solving two rows at once. For these, it goes from left
// to right and keeps the best ways to have come this far for each pair of shades. The best
// way has the lowest cost: roughly the bits that it takes to store the pixels, and to correct
// what would be wrong in the picture.
class ScreenshotSolver {
 public:
  ScreenshotSolver(const Bytes& picture, std::size_t width, std::size_t height);

  // Rows of a screenshot.
  struct Rows {
    int begin = 0;
    int end = 0;
  };

  /// How many of the best ways are kept. More take longer, but less gets lost.
  void setEffort(std::size_t ways) { ways_ = ways; }
  /// Finds the pixels of these rows from nothing.
  void solve(Screenshot& screenshot, Rows rows);
  void solve(Screenshot& screenshot) { solve(screenshot, allRows(screenshot)); }
  /// Solves the surroundings of wrong pixels again, going up and down in turn.
  void improve(Screenshot& screenshot, int times);

  double cost(const Screenshot& screenshot, Rows rows) const;
  double cost(const Screenshot& screenshot) const { return cost(screenshot, allRows(screenshot)); }

  /// Where most of the pixels are wrong, such as in photographs, they do not count from now
  /// on. Otherwise, these would decide everything.
  void ignoreHopeless(const Screenshot& screenshot);
  bool isIgnored(std::size_t pixel) const { return wrongCosts_[pixel] == 0.0f; }

  static Rows allRows(const Screenshot& screenshot) { return {0, static_cast<int>(screenshot.height)}; }

 private:
  // The pixel of the picture whose last samples are in a certain row or column of the
  // screenshot. The other ones are in the one or two preceding rows or columns. There is at most one, because
  // the picture is smaller.
  struct End {
    int pixel = -1;
    int samples = 0;
    bool three = false;  // four samples split as 1, 2, 1
  };
  struct Plan {
    std::vector<int> rowSamples, columnSamples;
    std::vector<End> rows, columns;
  };
  Plan planFor(const Screenshot& screenshot) const;

  // A way to fill two rows up to some column.
  struct Way {
    float cost = 0.0f;
    std::uint8_t upper = 0;  // the shades in this column
    std::uint8_t lower = 0;
    std::uint16_t previous = 0;              // the way up to the column before
    std::array<std::int16_t, 4> averages{};  // of the samples of each row of the picture
  };
  struct Columns {
    int begin = 0;
    int end = 0;
  };
  /// Solves `row` and the one below. What is outside of `columns` stays the same. If
  /// `knowsNext`, the row below these two is taken into account.
  void solveTwoRows(Screenshot& screenshot, const Plan& plan, int row, bool knowsNext, Columns columns);
  template <bool MaySpanThree>
  void solveRows(Screenshot& screenshot, const Plan& plan, int row, bool knowsNext, Columns columns);

  /// For each row of the screenshot, which of its pixels had a part in something wrong.
  std::vector<std::vector<bool>> suspects(const Screenshot& screenshot, const Plan& plan) const;

  const Bytes& picture_;
  std::size_t width_;
  std::size_t height_;
  std::vector<float> wrongCosts_;  // for each pixel of the picture
  std::size_t ways_ = 40;
  std::vector<std::vector<Way>> waysTo_;  // for each column
};

}  // namespace silpack::samba
