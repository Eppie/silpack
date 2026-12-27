#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/bytes.h"

namespace silpack::samba {

// Follows the pages of a PDF file, where most of the text looks like this:
//
//   (Diese)Tj
//   28.6254 0 Td
//   (Anmeldung)Tj
//
// The number says how far it is from the start of one word to the start of the next: the
// width of the word, which the PDF file tells us, and a gap of a whole number of dots.
class PdfPage {
 public:
  /// Finds the widths of the letters in each font.
  void readFonts(std::string_view frame);
  void next(std::uint8_t byte);

  // Replace horizontal moves by the size of the gap and a rounding error,
  // or restore them. Follow successive streams with the same font table.
  Bytes rewrite(ByteView bytes, bool compact);

  /// Whether we are in a number that says how far to move, or right before it.
  bool insideMove() const { return isMove_; }
  bool insideString() const { return insideString_; }

  // What the next character of the move is, by several guesses about the gap. If the
  // number so far rules one out, the nearest gap that is possible takes its place.
  struct Guess {
    char next = 0;             // a line feed stands for the end of the number
    std::size_t distance = 0;  // from the first guess, in dots
  };
  /// The gap is the same as the last one of its kind: between words, or inside one.
  Guess guessLikeLast(bool isBetweenWords) const { return guess(lastGap_[isBetweenWords]); }
  /// The gap is the same as last time between these two letters.
  Guess guessLikePair(std::uint8_t nextLetter) const;
  /// The next word starts a new line, as far to the left as this one.
  char guessNewLine() const;

  /// How far we are from the start of the line, in dots.
  std::size_t position() const { return static_cast<std::size_t>(fromLineStart_ / kDot); }
  /// Whether the last move was wide enough for a space.
  bool wasGapWide() const { return wasGapWide_; }
  std::uint64_t lastString() const { return lastString_; }
  std::uint8_t lastLetter() const { return lastLetter_; }
  std::size_t moveLength() const { return line_.size(); }

 private:
  static constexpr double kDot = 0.12;  // points; the printer had 600 dots per inch
  static constexpr int kWideGap = 12;   // dots

  struct Font {
    std::size_t first = 0;
    std::vector<double> widths;
  };

  std::string compactMove(std::string_view line) const;
  std::string restoreMove(std::string_view line) const;
  double distanceFor(int gap) const;
  void finishLine();
  Guess guess(int gap) const;
  std::string moveFor(int gap) const;

  std::map<std::string, Font, std::less<>> fonts_;
  const Font* font_ = nullptr;
  double size_ = 0.0;

  std::string line_;
  bool isMove_ = false;
  bool insideString_ = false;
  bool isEscaped_ = false;

  double width_ = 0.0;  // of the last string, in tenths of a point
  std::uint64_t lastString_ = 0;
  std::uint8_t lastLetter_ = 0;
  double fromLineStart_ = 0.0;
  bool wasGapWide_ = false;
  std::array<int, 2> lastGap_{};
  std::map<std::uint32_t, int> gapOfPair_;
  std::uint8_t letterBeforeGap_ = 0;
  int gap_ = 0;
};

}  // namespace silpack::samba
