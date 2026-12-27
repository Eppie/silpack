#pragma once

#include <cstdint>

namespace silpack::reymont {

// Lengths are in TeX's scaled points, 65,536 to a point, unless they say otherwise.
using Length = std::int64_t;

// What TeX knows about the font of the novel, PL Roman at 10.95 points. It has the same letters
// and measures as Knuth's Computer Modern Roman, plus the Polish ones.
namespace roman_font {

/// 0 for a character that we know nothing about.
Length width(std::uint8_t character);

/// The space that is added between some pairs of letters is always a multiple of this step.
/// Negative steps bring the letters closer to each other.
Length kern(int steps);
inline constexpr double kKernStep = 1000.0 / 36.0;  // in thousandths of the font size

// The space between words, and by how much it stretches and shrinks to fill a line.
struct WordSpace {
  Length width, stretch, shrink;
};
WordSpace wordSpace();
/// TeX lets the space after a capital letter stretch a little less, and shrink a little more.
WordSpace wordSpaceAfterCapital();

}  // namespace roman_font

}  // namespace silpack::reymont
