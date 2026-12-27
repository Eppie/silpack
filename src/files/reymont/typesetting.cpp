#include "files/reymont/typesetting.h"

#include <cmath>
#include <cstdlib>

#include "files/reymont/pdf_writer.h"

namespace silpack::reymont {
namespace {

struct Flexibility {
  Length stretch, shrink;
};
Flexibility flexibilityOf(const Measure& line) {
  const roman_font::WordSpace normal = roman_font::wordSpace();
  const roman_font::WordSpace special = roman_font::wordSpaceAfterCapital();
  const Length count = line.spaces - line.spacesAfterCapitals;
  return {count * normal.stretch + line.spacesAfterCapitals * special.stretch,
          count * normal.shrink + line.spacesAfterCapitals * special.shrink};
}

Length nearest(double length) { return static_cast<Length>(std::floor(length + 0.5)); }

}  // namespace

bool isCapital(std::uint8_t c) { return c >= 'A' && c <= 'Z'; }

bool isLetter(std::uint8_t c) {
  constexpr std::uint8_t kFi = 014, kFl = 015, kOpeningQuote = 0377;
  return isCapital(c) || (c >= 'a' && c <= 'z') || (c >= 0x80 && c != kOpeningQuote) || c == kFi || c == kFl;
}

void Measure::addSpace(bool afterCapital) {
  width += roman_font::wordSpace().width;
  ++spaces;
  spacesAfterCapitals += afterCapital;
}

Spacing naturalSpacing() { return {roman_font::wordSpace().width, roman_font::wordSpace().width}; }

Spacing justify(const Measure& line, Length width) {
  if (line.spaces == 0) return naturalSpacing();
  const roman_font::WordSpace normal = roman_font::wordSpace();
  const roman_font::WordSpace special = roman_font::wordSpaceAfterCapital();
  const auto [stretch, shrink] = flexibilityOf(line);
  const Length missing = width - line.width;
  if (missing >= 0) {
    const double ratio = static_cast<double>(missing) / static_cast<double>(stretch);
    return {normal.width + nearest(ratio * static_cast<double>(normal.stretch)),
            special.width + nearest(ratio * static_cast<double>(special.stretch))};
  }
  const double ratio = -missing > shrink ? 1.0 : static_cast<double>(-missing) / static_cast<double>(shrink);
  return {normal.width - nearest(ratio * static_cast<double>(normal.shrink)),
          special.width - nearest(ratio * static_cast<double>(special.shrink))};
}

Spacing spacingOfLastLine(const Measure& line, Length width) {
  return line.width > width ? justify(line, width) : naturalSpacing();
}

double stretchOf(const Measure& line, Length width) {
  const auto [stretch, shrink] = flexibilityOf(line);
  const Length missing = width - line.width;
  return static_cast<double>(missing) / static_cast<double>((missing >= 0 ? stretch : shrink) + 1);
}

LineSource::LineSource(std::string_view text, bool isHyphenated) {
  std::uint8_t last = 0;
  bool followsSpace = false;
  const auto add = [&](std::uint8_t letter) {
    items.push_back({letter, followsSpace, isCapital(last)});
    last = letter;
    followsSpace = false;
  };
  for (const char c : text) {
    if (c == ' ') {
      followsSpace = true;
    } else {
      add(static_cast<std::uint8_t>(c));
    }
  }
  if (isHyphenated) add('-');
}

std::string LineMover::next(bool isIndented) {
  const Length x = (isIndented - isIndented_) * kIndent + leadX_;
  const Length y = kLineSkip + leadY_;
  const Rounded roundedX = roundToPdfUnits(x);
  const Rounded roundedY = roundToPdfUnits(y);
  leadX_ = x - roundedX.length;
  leadY_ = y - roundedY.length;
  isIndented_ = isIndented;
  return ' ' + asDecimal(roundedX.number) + ' ' + asDecimal(-roundedY.number) + std::string(kMove);
}

int kernSteps(int skip) { return static_cast<int>(std::floor(skip / roman_font::kKernStep + 0.5)); }

Measure measure(const TextLine& line) {
  Measure result;
  for (std::size_t i = 0; i < line.letters.size(); ++i) {
    if (isSpace(line.skips[i])) {
      result.addSpace(i > 0 && isCapital(static_cast<std::uint8_t>(line.letters[i - 1])));
    } else {
      result.addKern(kernSteps(line.skips[i]));
    }
    result.addLetter(static_cast<std::uint8_t>(line.letters[i]));
  }
  return result;
}

std::size_t countSurprises(const TextLine& line, const Spacing& spacing, Length lead) {
  Pen pen(lead);
  std::size_t surprises = 0;
  for (std::size_t i = 0; i < line.letters.size(); ++i) {
    if (isSpace(line.skips[i])) {
      const bool afterCapital = i > 0 && isCapital(static_cast<std::uint8_t>(line.letters[i - 1]));
      pen.advance(afterCapital ? spacing.afterCapital : spacing.normal);
    } else {
      pen.advance(roman_font::kern(kernSteps(line.skips[i])));
    }
    surprises += pen.expectedSkip() != line.skips[i];
    pen.skip(line.skips[i]);
    pen.addLetter(static_cast<std::uint8_t>(line.letters[i]));
  }
  return surprises;
}

}  // namespace silpack::reymont
