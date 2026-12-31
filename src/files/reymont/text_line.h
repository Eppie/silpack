#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "core/array.h"

namespace silpack::reymont {

// A line of text as the PDF file shows it: letters with skips between them, such as
//
//   [(z)-362(na)28(wrotem)]TJ
//
// There are no spaces, only wide skips.
struct TextLine {
  std::string letters;
  Array<int> skips;  // before each letter, to the right, in thousandths of the font size

  bool operator==(const TextLine&) const = default;
};

/// Whether a skip is so wide that it stands for a space.
constexpr bool isSpace(int skip) { return skip > 180; }

/// Reads a line from the start of `code`, or nothing if it is not exactly how writeLine() would write it.
/// `length` becomes the number of characters read.
std::optional<TextLine> readLine(std::string_view code, std::size_t& length);
std::string writeLine(const TextLine& line);

}  // namespace silpack::reymont
