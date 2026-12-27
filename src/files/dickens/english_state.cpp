#include "files/dickens/english_state.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::dickens {
namespace {

bool isLetter(std::uint8_t c) { return c >= 128 || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z'); }
bool isSentenceEnd(std::uint8_t c) { return c == '.' || c == '!' || c == '?'; }

}  // namespace

EnglishState::EnglishState() : followers_(std::size_t{1} << kFollowerBits) {}

std::uint64_t EnglishState::current() const { return word_ != 0 ? word_ : hashOf({gapSoFar_, 0x51}); }

void EnglishState::next(std::uint8_t byte) {
  const bool letter = isLetter(byte) || (byte == '\'' && word_ != 0 && isLetter(last_));
  if (letter) {
    if (word_ == 0) {
      class_ = byte >= 128 ? byte : 0;
      capital_ = (byte >= 'A' && byte <= 'Z') || last_ == 0x01;
      gap_ = gapSoFar_;
      gapSoFar_ = 0;
    }
    word_ = hashOf({word_, static_cast<std::uint8_t>(byte >= 128 ? byte : byte | 0x20)});
    if (byte < 128) {
      spelling_ = hashOf({spelling_, static_cast<std::uint8_t>(byte | 0x20)});
      ++spelled_;
      lastLetters_ = (lastLetters_ << 8 | (byte | 0x20u)) & 0xFFFFFF;
    }
    ++letters_;
  } else {
    finishWord();
    gapSoFar_ = hashOf({gapSoFar_, byte});
    if (isSentenceEnd(byte)) wordsInSentence_ = 0;
    if (byte == '"') quotes_ ^= 1;
    // A single quote after a letter or a mark ends a quotation, anywhere else it opens one.
    if (byte == '\'') {
      const bool closes = isLetter(last_) || last_ == ',' || last_ == '-' || isSentenceEnd(last_);
      quotes_ = closes ? quotes_ & ~2u : quotes_ | 2u;
    }
    if (byte == '\n') quotes_ = 0;
  }
  last_ = byte;
}

void EnglishState::finishWord() {
  if (word_ == 0) return;
  followers_[slot(words_[0])] = word_;
  followers_[slot(words_[0] * 31 + words_[1])] = word_;
  std::copy_backward(words_.begin(), words_.end() - 1, words_.end());
  std::copy_backward(classes_.begin(), classes_.end() - 1, classes_.end());
  words_[0] = word_;
  classes_[0] = class_;
  word_ = 0;
  letters_ = 0;
  spelling_ = 0;
  spelled_ = 0;
  lastLetters_ = 0;
  capitals_ = capitals_ << 1 | (capital_ ? 1u : 0u);
  ++wordsInSentence_;
}

}  // namespace silpack::dickens
