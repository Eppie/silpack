#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/bytes.h"

namespace silpack::samba {

// Most of the manuals are in there several times, as SGML, HTML, PDF and so on. The words
// are the same, but the markup and the line breaks differ. This looks for repeats in just
// the letters, and remembers where there was a gap between them.
class LetterMatch {
 public:
  LetterMatch(std::size_t minLength, std::size_t minNearby);

  /// Takes in a byte of text. Spaces, markup and punctuation all count as gaps.
  void next(std::uint8_t byte);
  /// Something came that is not text.
  void gap() { isGapPending_ = true; }

  bool hasMatch() const { return position_ != 0; }
  /// The letter to expect, always in lower case, and the one after it. 0 if there is no match.
  std::uint8_t expected() const { return hasMatch() ? letters_[position_] : std::uint8_t{0}; }
  std::uint8_t expectedAfter() const {
    return hasMatch() && position_ + 1 < letters_.size() ? letters_[position_ + 1] : std::uint8_t{0};
  }
  /// Whether there was a gap before the expected letter, and whether we have had one.
  bool expectsGap() const { return hasMatch() && gapBefore_[position_]; }
  bool isGapPending() const { return isGapPending_; }
  /// How many letters in a row were right, on a scale from 0 to 15.
  std::size_t lengthLevel() const;

 private:
  void addLetter(std::uint8_t letter);
  std::size_t matchingLetters(std::size_t position) const;
  void find();

  std::size_t minLength_;
  std::size_t minNearby_;
  Bytes letters_ = {0};
  std::vector<bool> gapBefore_ = {false};
  bool isGapPending_ = false;

  std::vector<std::uint32_t> lastSeen_;  // by hash of the last minLength letters: the place after them
  std::size_t position_ = 0;             // where the expected letter is; 0 means no match
  std::size_t length_ = 0;
  std::size_t lost_ = 0;  // where the last match went wrong; 0 if we gave up on it
  std::size_t lettersSinceLost_ = 0;
};

}  // namespace silpack::samba
