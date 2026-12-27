#pragma once

#include <cstdint>
#include <string>

#include "files/reymont/roman_font.h"

// How pdfTeX turned positions into numbers. It rounded each number, and remembered by how much the
// positions in the PDF file were off, to make up for it with the next number.
namespace silpack::reymont {

// The nearest multiple of 1/10^digits of a unit.
struct Rounded {
  std::int64_t number;
  Length length;  // of that many, as pdfTeX calculates it
};
Rounded roundTo(Length length, Length unit, int digits);

/// How many thousandths of a PDF unit (1/72 inch) a length is.
Rounded roundToPdfUnits(Length length);

/// A number that counts thousandths, without unnecessary zeros: -13.55.
std::string asDecimal(std::int64_t thousandths);

// Where the next letter goes. In the PDF file, letters follow each other, and numbers between them
// say how many thousandths of the font size to skip. Letters have a whole number of thousandths as
// their width there, so every now and then a skip of 1 or -1 is necessary.
class Pen {
 public:
  /// `lead` says how far TeX's position is ahead of that in the PDF file.
  explicit Pen(Length lead) : lead_(lead) {}

  /// TeX moves on by this much.
  void advance(Length length) { lead_ += length; }
  /// What pdfTeX would skip here. 0 means that it writes no number.
  int expectedSkip() const;
  void skip(int thousandths);
  void addLetter(std::uint8_t letter);

 private:
  Length lead_;
};

}  // namespace silpack::reymont
