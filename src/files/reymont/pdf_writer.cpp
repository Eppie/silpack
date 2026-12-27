#include "files/reymont/pdf_writer.h"

#include <array>
#include <cstdlib>

namespace silpack::reymont {
namespace {

// The font size in the PDF file is 10.909, which is not exactly 10.95 points.
constexpr Length kSizeInPdf = 717614;

}  // namespace

Rounded roundTo(Length length, Length unit, int digits) {
  Length scale = 1;
  for (int i = 0; i < digits; ++i) scale *= 10;
  const Length magnitude = std::abs(length);
  const Length number = (magnitude * scale + unit / 2) / unit;
  const Length rounded = magnitude - (magnitude * scale - number * unit) / scale;
  return length < 0 ? Rounded{-number, -rounded} : Rounded{number, rounded};
}

Rounded roundToPdfUnits(Length length) {
  constexpr Length kHundredUnits = 6578176;
  return roundTo(length, kHundredUnits, 5);
}

std::string asDecimal(std::int64_t thousandths) {
  std::string digits = std::to_string(std::abs(thousandths));
  if (digits.size() < 4) digits.insert(0, 4 - digits.size(), '0');
  std::string text = digits.substr(0, digits.size() - 3) + '.' + digits.substr(digits.size() - 3);
  text.erase(text.find_last_not_of('0') + 1);
  if (text.ends_with('.')) text.pop_back();
  return thousandths < 0 ? '-' + text : text;
}

int Pen::expectedSkip() const { return static_cast<int>(roundTo(lead_, kSizeInPdf, 3).number); }

void Pen::skip(int thousandths) {
  const Rounded expected = roundTo(lead_, kSizeInPdf, 3);
  lead_ -= thousandths == expected.number ? expected.length : thousandths * kSizeInPdf / 1000;
}

void Pen::addLetter(std::uint8_t letter) {
  static const auto kSurplus = [] {
    std::array<Length, 256> surplus{};
    for (std::size_t i = 0; i < surplus.size(); ++i) {
      const Length width = roman_font::width(static_cast<std::uint8_t>(i));
      surplus[i] = width - roundTo(width, kSizeInPdf, 3).length;
    }
    return surplus;
  }();
  lead_ += kSurplus[letter];
}

}  // namespace silpack::reymont
