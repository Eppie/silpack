#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "files/reymont/roman_font.h"
#include "files/reymont/text_line.h"

// How TeX set the paragraphs of the novel.
namespace silpack::reymont {

// The layout of a page.
inline constexpr Length kLineWidth = 376 * 65536;
inline constexpr Length kIndent = 1833918;    // of the first line of a paragraph
inline constexpr Length kLineSkip = 891290;  // from one line to the next: 13.6 points

bool isLetter(std::uint8_t c);
bool isCapital(std::uint8_t c);

// How wide a piece of text is before its spaces are stretched or shrunk.
struct Measure {
  Length width = 0;
  int spaces = 0;
  int spacesAfterCapitals = 0;

  void addLetter(std::uint8_t letter) { width += roman_font::width(letter); }
  void addKern(int steps) { width += roman_font::kern(steps); }
  void addSpace(bool afterCapital);
};

// How wide each space in a line is.
struct Spacing {
  Length normal;
  Length afterCapital;
};
Spacing naturalSpacing();
/// Stretches or shrinks the spaces so that the line is `width` wide.
Spacing justify(const Measure& line, Length width);
/// The last line of a paragraph need not be full, but it must not be too wide.
Spacing spacingOfLastLine(const Measure& line, Length width);

/// How far the spaces must stretch, or shrink if this is negative. 1 is what the font is meant for.
double stretchOf(const Measure& line, Length width);

// Everything about a line that takes part in its typesetting.
struct LineSource {
  struct Item {
    std::uint8_t letter;
    bool followsSpace;
    bool followsCapital;  // before the space, if there is one
  };
  std::vector<Item> items;

  /// From text with real spaces. A word that is split gets a hyphen.
  LineSource(std::string_view text, bool isHyphenated);
};

/// How wide a line is, without its indent.
constexpr Length widthOfLine(bool isIndented) { return kLineWidth - (isIndented ? kIndent : 0); }

// Writes the moves from one line to the next into the PDF file.
class LineMover {
 public:
  /// About the first line: whether it is indented, and how far TeX's position is ahead of that in the
  /// PDF file.
  LineMover(bool isIndented, Length leadX, Length leadY)
      : isIndented_(isIndented), leadX_(leadX), leadY_(leadY) {}

  std::string next(bool isIndented);
  /// The lead of the current line.
  Length leadX() const { return leadX_; }

 private:
  bool isIndented_;
  Length leadX_, leadY_;
};
inline constexpr std::string_view kMove = " Td";

/// How many steps of kerning a skip between two letters stands for.
int kernSteps(int skip);

/// Measures a line from the PDF file. Its skips tell the kerning.
Measure measure(const TextLine& line);
/// How many skips differ from what pdfTeX would write. `lead` is as in Pen.
std::size_t countSurprises(const TextLine& line, const Spacing& spacing, Length lead);

}  // namespace silpack::reymont
