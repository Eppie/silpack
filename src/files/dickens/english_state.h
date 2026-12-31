#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/array.h"

namespace silpack::dickens {

// Follows the words and sentences of English text, whose words may be coded by
// encodeWords(): bytes above 127 count as letters. Words ignore case.
class EnglishState {
 public:
  EnglishState();

  void next(std::uint8_t byte);

  /// Hash of the current word so far, or of the bytes since the last word if there is none yet.
  std::uint64_t current() const;
  std::size_t letters() const { return letters_; }
  /// Hash of a finished word: 1 is the latest. At most kMaxAge.
  std::uint64_t word(std::size_t age) const { return words_[age - 1]; }
  /// The class of a finished word: the first byte of its code, or 0 if it has none.
  std::uint8_t wordClass(std::size_t age) const { return classes_[age - 1]; }
  static constexpr std::size_t kMaxAge = 8;
  /// Hash of the bytes between the latest finished word and the current one.
  std::uint64_t gap() const { return gap_; }

  /// The word that followed the latest word the last time it came, and the same for the
  /// latest two words.
  std::uint64_t followerOfOne() const { return followers_[slot(words_[0])]; }
  std::uint64_t followerOfTwo() const { return followers_[slot(words_[0] * 31 + words_[1])]; }

  /// Whether each of the last words started with a capital, as bits, the latest lowest.
  std::uint32_t capitals() const { return capitals_; }
  std::size_t wordsInSentence() const { return wordsInSentence_; }
  /// 1 inside double quotes, 2 inside single ones, 3 for both.
  std::uint32_t quotes() const { return quotes_; }
  std::uint8_t lastByte() const { return last_; }
  /// Hash of the letters of the current word so far, without its code, and how many.
  std::uint64_t spelling() const { return spelling_; }
  std::size_t spelled() const { return spelled_; }
  /// The last three letters of the current word, one byte each.
  std::uint32_t lastLetters() const { return lastLetters_; }
  std::uint8_t currentClass() const { return class_; }

 private:
  static constexpr int kFollowerBits = 22;
  static std::size_t slot(std::uint64_t key) { return (key * 0x9E3779B97F4A7C15) >> (64 - kFollowerBits); }
  void finishWord();

  std::uint64_t word_ = 0;  // 0 between words
  std::size_t letters_ = 0;
  std::uint8_t class_ = 0;
  std::uint64_t spelling_ = 0;
  std::size_t spelled_ = 0;
  std::uint32_t lastLetters_ = 0;
  bool capital_ = false;
  std::array<std::uint64_t, kMaxAge> words_{};
  std::array<std::uint8_t, kMaxAge> classes_{};
  std::uint64_t gap_ = 0;
  std::uint64_t gapSoFar_ = 0;
  std::uint32_t capitals_ = 0;
  std::size_t wordsInSentence_ = 0;
  std::uint32_t quotes_ = 0;
  std::uint8_t last_ = '\n';
  Array<std::uint64_t> followers_;
};

}  // namespace silpack::dickens
