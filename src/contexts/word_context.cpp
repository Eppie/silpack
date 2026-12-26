#include "contexts/word_context.h"

namespace xmlpack {
namespace {

/// The lower-case form of an ASCII letter, or 0 for any other byte.
char asLetter(char c) {
  const char lower = static_cast<char>(c | 0x20);
  return lower >= 'a' && lower <= 'z' ? lower : '\0';
}

}  // namespace

std::optional<std::uint64_t> WordContext::next(std::uint8_t byte) {
  xml_.next(byte);
  if (!xml_.insideText()) {
    finishWord();
    return std::nullopt;
  }

  const char c = static_cast<char>(byte);
  const bool apostrophe = c == '\'' && word_ != 0;  // as in "look'd"
  if (const char letter = apostrophe ? c : asLetter(c)) {
    word_ = hashOf({word_, static_cast<std::uint8_t>(letter)});
  } else {
    finishWord();
    separator_ = c == '>' || c == '\n' || c == '\r' ? ' ' : c;
  }

  std::uint64_t context = word_ != 0 ? word_ : hashOf({static_cast<std::uint8_t>(separator_)});
  for (std::size_t i = 0; i < previousWords_; ++i) context = hashOf({context, finishedWords_[i]});
  return context;
}

void WordContext::finishWord() {
  if (word_ == 0) return;
  finishedWords_[1] = finishedWords_[0];
  finishedWords_[0] = word_;
  word_ = 0;
}

}  // namespace xmlpack
