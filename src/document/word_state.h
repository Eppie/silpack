#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "bytes.h"
#include "document/xml_state.h"

namespace xmlpack {

// Follows the words in the text between tags. Words ignore case, and whatever separates
// them is skipped, tags included.
class WordState {
 public:
  /// `xml` must already have taken in `byte`.
  void next(const XmlState& xml, std::uint8_t byte);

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

}  // namespace xmlpack
