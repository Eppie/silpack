#include "files/samba/letter_match.h"

#include <algorithm>

namespace silpack::samba {
namespace {

constexpr int kTableBits = 20;
constexpr std::size_t kLongestCompared = 200;
constexpr std::size_t kNearby = 60;         // how far around a lost match to look for it again
constexpr std::size_t kGiveUpAfter = 400;   // letters

/// The plain version of a letter in lower case, or 0 for any other byte.
std::uint8_t asLetter(std::uint8_t byte) {
  const auto lower = static_cast<std::uint8_t>(byte | 0x20);
  if (lower >= 'a' && lower <= 'z' && byte < 128) return lower;
  switch (byte) {  // German, in Latin-1
    case 0xE4: case 0xC4: return 'a';
    case 0xF6: case 0xD6: return 'o';
    case 0xFC: case 0xDC: return 'u';
    case 0xDF: return 's';
    default: return 0;
  }
}

}  // namespace

LetterMatch::LetterMatch(std::size_t minLength, std::size_t minNearby)
    : minLength_(minLength), minNearby_(minNearby), lastSeen_(std::size_t{1} << kTableBits) {}

void LetterMatch::next(std::uint8_t byte) {
  // Some fonts have a single character for these pairs.
  if (byte == 0xAE || byte == 0x1C) {
    addLetter('f');
    addLetter('i');
  } else if (const std::uint8_t letter = asLetter(byte)) {
    addLetter(letter);
  } else if (byte != '"') {  // which TeX uses to write German letters
    isGapPending_ = true;
  }
}

void LetterMatch::addLetter(std::uint8_t letter) {
  if (position_ != 0) {
    if (letters_[position_] == letter) {
      ++length_;
      ++position_;
    } else {
      lost_ = position_;
      lettersSinceLost_ = 0;
      position_ = 0;
      length_ = 0;
    }
  }
  letters_.push_back(letter);
  gapBefore_.push_back(isGapPending_);
  isGapPending_ = false;
  find();
}

std::size_t LetterMatch::matchingLetters(std::size_t position) const {
  std::size_t length = 0;
  while (length < std::min(kLongestCompared, position - 1) &&
         letters_[position - 1 - length] == letters_[letters_.size() - 1 - length]) {
    ++length;
  }
  return length;
}

void LetterMatch::find() {
  const std::size_t size = letters_.size();
  if (size <= minLength_) return;
  std::uint64_t hash = 0;
  for (std::size_t i = 1; i <= minLength_; ++i) hash = (hash + letters_[size - i]) * 0x2F0B4C47D1A9B6E5;
  std::uint32_t& lastSeen = lastSeen_[hash >> (64 - kTableBits)];

  if (position_ == 0 && lost_ != 0) {
    // Perhaps one version has a few words more than the other.
    if (++lettersSinceLost_ > kGiveUpAfter) {
      lost_ = 0;
    } else if (lettersSinceLost_ >= minNearby_) {
      const std::size_t expected = lost_ + lettersSinceLost_;
      for (std::size_t i = 0; i < kNearby * 2 && position_ == 0; ++i) {
        const std::size_t place = i % 2 == 0 ? expected + i / 2 : expected - std::min(expected, i / 2 + 1);
        if (place <= minNearby_ || place >= size - 1) continue;
        const std::size_t length = matchingLetters(place);
        if (length < minNearby_) continue;
        position_ = place;
        length_ = length;
      }
    }
  }
  if (lastSeen != 0 && length_ < minLength_) {
    const std::size_t length = matchingLetters(lastSeen);
    if (length >= minLength_ && length > length_) {
      position_ = lastSeen;
      length_ = length;
    }
  }
  if (position_ != 0) lost_ = 0;
  lastSeen = static_cast<std::uint32_t>(size);
}

std::size_t LetterMatch::lengthLevel() const {
  if (length_ < 8) return length_;
  if (length_ < 24) return 8 + (length_ - 8) / 4;
  return std::min<std::size_t>(12 + (length_ - 24) / 32, 15);
}

}  // namespace silpack::samba
