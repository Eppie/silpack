#include "core/input/word_state.h"

#include <algorithm>
#include <utility>

#include "core/hash.h"

namespace silpack {
namespace {

/// The lower-case form of a letter, or 0 for any other byte. Bytes above 127 are parts of
/// accented letters.
char asLetter(std::uint8_t byte) {
  if (byte >= 128) return static_cast<char>(byte);
  const char lower = static_cast<char>(byte | 0x20);
  return lower >= 'a' && lower <= 'z' ? lower : '\0';
}

bool isLineBreak(char c) { return c == '\n' || c == '\r'; }

constexpr int kNearLineStart = 8;  // columns

}  // namespace

void WordState::next(bool insideText, std::uint8_t byte) {
  insideText_ = insideText;
  const char c = static_cast<char>(byte);
  column_ = c == '\n' ? 0 : column_ + 1;

  const bool isText = insideText && c != '>';
  const bool apostrophe = c == '\'' && word_ != 0;  // as in "look'd"
  const char letter = !isText ? '\0' : apostrophe ? c : asLetter(byte);
  if (letter != 0) {
    word_ = hashOf({word_, static_cast<std::uint8_t>(letter)});
    letters_ += letter;
    if (awaitingFirstWord_) firstWordOfLine_ = word_;
  } else {
    finishWord();
  }

  if (isText && letter == 0) {
    separator_ = isLineBreak(c) ? ' ' : c;
    if (separator_ != ' ') {
      punctuation_ = c;
      wordsSincePunctuation_ = 0;
    }
  }
  if (c == '>' && insideText && column_ < kNearLineStart) {
    firstWordOfLine_ = 0;
    awaitingFirstWord_ = true;
  }

  if (insideText) {
    const std::uint8_t plain = c == '>' || isLineBreak(c) ? std::uint8_t{' '} : byte;
    if (plain != ' ' || (lastPlainBytes_ & 0xFF) != ' ') {
      lastPlainBytes_ = lastPlainBytes_ << 8 | plain;
      plainText_.push_back(plain);
    }
  }
}

std::uint64_t WordState::current() const {
  return word_ != 0 ? word_ : hashOf({static_cast<std::uint8_t>(separator_)});
}

void WordState::finishWord() {
  if (word_ == 0) return;
  std::copy_backward(previous_.begin(), previous_.end() - 1, previous_.end());
  previous_[0] = std::exchange(word_, 0);
  previousLetters_ = std::exchange(letters_, {});
  ++wordsSincePunctuation_;
  awaitingFirstWord_ = false;
}

}  // namespace silpack
