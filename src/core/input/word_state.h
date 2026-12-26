#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "core/bytes.h"

namespace silpack {

// Follows the words in text, which may be interrupted by markup. Words ignore case, and
// whatever separates them is skipped, markup included.
class WordState {
 public:
  /// `insideText` says whether the byte after this one belongs to the text, not to markup.
  void next(bool insideText, std::uint8_t byte);

  /// Whether the next byte belongs to the text.
  bool insideText() const { return insideText_; }

  /// Hash of the current word so far, or of the separator before it if there is none yet.
  std::uint64_t current() const;
  /// The letters of the current word so far.
  const std::string& letters() const { return letters_; }
  /// Hash of a finished word: 1 is the latest. At most kMaxAge.
  std::uint64_t previous(std::size_t age) const { return previous_[age - 1]; }
  static constexpr std::size_t kMaxAge = 4;
  /// The letters of the latest finished word.
  const std::string& previousLetters() const { return previousLetters_; }

  /// The last byte between words; tags, line breaks and spaces count as spaces.
  char separator() const { return separator_; }
  /// The last byte between words that was not a space.
  char punctuation() const { return punctuation_; }
  int wordsSincePunctuation() const { return wordsSincePunctuation_; }
  /// The first word after the latest tag that started a line.
  std::uint64_t firstWordOfLine() const { return firstWordOfLine_; }

  /// The text with every run of tags, line breaks and spaces reduced to one space.
  const Bytes& plainText() const { return plainText_; }
  /// The last eight bytes of plainText().
  std::uint64_t lastPlainBytes() const { return lastPlainBytes_; }

 private:
  void finishWord();

  bool insideText_ = false;
  std::uint64_t word_ = 0;  // 0 between words
  std::string letters_;
  std::array<std::uint64_t, kMaxAge> previous_{};
  std::string previousLetters_;
  char separator_ = 0;
  char punctuation_ = 0;
  int wordsSincePunctuation_ = 0;

  int column_ = 0;
  bool awaitingFirstWord_ = false;
  std::uint64_t firstWordOfLine_ = 0;

  Bytes plainText_;
  std::uint64_t lastPlainBytes_ = 0;
};

}  // namespace silpack
