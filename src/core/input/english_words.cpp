#include "core/input/english_words.h"

#include <algorithm>
#include <bit>

#include "core/hash.h"

namespace silpack {
namespace {

constexpr std::size_t kEndingLength = 3;
constexpr std::size_t kStemLength = 5;

/// Keeps the last three words, as 16 bits each.
void addFollower(std::uint64_t& followers, std::uint64_t word) {
  followers = (followers << 16 | word >> 48) & 0xFFFFFFFFFFFF;
}

}  // namespace

std::size_t EnglishWords::slotOfOne() const { return hashOf({previous(1), 1}) >> (64 - kSlotBits); }
std::size_t EnglishWords::slotOfTwo() const { return hashOf({previous(1), previous(2)}) >> (64 - kSlotBits); }

void EnglishWords::letter(std::uint8_t lower) {
  if (letters_.empty()) {
    word_ = 0;
  } else {
    noteStart(lower);
  }
  word_ = hashOf({word_, lower});
  letters_ += static_cast<char>(lower);
  findStart();
}

void EnglishWords::noteStart(std::uint8_t next) { starts_[word_ >> (64 - 22)] = {wordsCounted_ + 1, next}; }

void EnglishWords::findStart() {
  const Start& start = starts_[word_ >> (64 - 22)];
  recentLetter_ = start.next;
  recentDistance_ =
      std::min<std::size_t>(static_cast<std::size_t>(std::bit_width(wordsCounted_ + 1 - start.word)), 15);
}

void EnglishWords::separator(std::uint8_t byte) {
  endWord();
  separators_ = hashOf({separators_, byte});
  if (byte == ' ') return;
  punctuation_ = byte;
  wordsSincePunctuation_ = 0;
  if (byte == '.' || byte == ';' || byte == ':' || byte == '?' || byte == '!') startSentence();
}

void EnglishWords::startSentence() {
  firstOfSentence_ = 0;
  wordsInSentence_ = 0;
}

bool EnglishWords::countWord() {
  constexpr std::uint32_t kRareEvery = 1000;  // words
  const std::uint32_t count = ++counts_[word_ >> (64 - kSlotBits)];
  ++wordsCounted_;
  return count < 3 || count < wordsCounted_ / kRareEvery;
}

void EnglishWords::endWord() {
  if (letters_.empty()) return;
  noteStart(1);
  recentLetter_ = 0;
  addFollower(afterOne_[slotOfOne()], word_);
  addFollower(afterTwo_[slotOfTwo()], word_);
  std::copy_backward(previous_.begin(), previous_.end() - 1, previous_.end());
  Word& word = previous_[0];
  word = {word_, 0, 0, letters_.size()};
  for (std::size_t i = letters_.size() - std::min(letters_.size(), kEndingLength); i < letters_.size(); ++i)
    word.ending = hashOf({word.ending, static_cast<std::uint8_t>(letters_[i])});
  for (std::size_t i = 0; i < std::min(letters_.size(), kStemLength); ++i)
    word.stem = hashOf({word.stem, static_cast<std::uint8_t>(letters_[i])});
  if (countWord()) {
    std::copy_backward(previousRare_.begin(), previousRare_.end() - 1, previousRare_.end());
    previousRare_[0] = word_;
  }
  letters_.clear();
  separators_ = 0;
  ++wordsSincePunctuation_;
  if (++wordsInSentence_ == 1) firstOfSentence_ = word_;
}

}  // namespace silpack
