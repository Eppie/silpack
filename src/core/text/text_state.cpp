#include "core/text/text_state.h"

#include <string_view>
#include <utility>

namespace silpack::text {
namespace {

bool isLetter(std::uint8_t byte) { return (byte | 0x20) >= 'a' && (byte | 0x20) <= 'z'; }

}  // namespace

TextState::TextState(const History& history, Array<Section> sections, IdentifierMatch match)
    : history_(history), sections_(std::move(sections)), identifierMatch_(match) {
  if (!sections_.empty()) kind_ = sections_[0].kind;
}

void TextState::next(std::uint8_t byte) {
  const bool wasText = isText();
  code_.next(history_.bytes());
  if (identifierMatch_ == IdentifierMatch::kEnabled &&
      (kind_ == TextKind::kCode || kind_ == TextKind::kScript))
    tokenMatch_.next(history_.bytes());
  if (kind_ == TextKind::kMarkup) markup_.next(byte);
  if (kind_ == TextKind::kPdfPage) page_.next(byte);
  words_.next(isText(), byte);
  feedLetters(byte, wasText);
  linesBefore_ += byte == '\n';
  while (section_ + 1 < sections_.size() && history_.bytes().size() >= sections_[section_].end)
    enterSection();
}

void TextState::enterSection() {
  const TextKind last = kind_;
  const std::size_t start = std::exchange(sectionStart_, sections_[section_].end);
  kind_ = sections_[++section_].kind;
  markup_.reset();
  linesBefore_ = 0;
  insideCommand_ = false;
  if (last == TextKind::kPdfFrame) {
    const Bytes& bytes = history_.bytes();
    page_ = PdfPage();
    page_.readFonts({reinterpret_cast<const char*>(bytes.data()) + start, sectionStart_ - start});
  }
}

bool TextState::isText() const {
  switch (kind_) {
    case TextKind::kMarkup: return !markup_.insideTag();
    case TextKind::kPdfPage: return page_.insideString();
    default: return true;
  }
}

void TextState::feedLetters(std::uint8_t byte, bool wasText) {
  switch (kind_) {
    case TextKind::kCode:
    case TextKind::kScript:
    case TextKind::kPdfFrame: return;
    case TextKind::kMarkup:
      if (byte == '&' && wasText) insideCommand_ = true;
      if (!wasText || !isText() || insideCommand_) {
        letters_.gap();
      } else {
        letters_.next(byte);
      }
      if (!isLetter(byte) && byte != '&') insideCommand_ = false;
      return;
    case TextKind::kPdfPage:
      if (wasText && page_.insideString()) {
        letters_.next(byte);
      } else if (page_.insideString() && page_.wasGapWide()) {
        letters_.gap();
      }
      return;
    case TextKind::kTex:
      if (byte == '\\') {
        insideCommand_ = true;
      } else if (insideCommand_ && isLetter(byte)) {
        letters_.gap();
      } else {
        insideCommand_ = false;
        letters_.next(byte);
      }
      return;
    case TextKind::kManual:
      // Commands take up a line that starts with a period. There are also \fB and the like.
      if (history_.column() == 1 && byte == '.') insideCommand_ = true;
      if (byte == '\n') insideCommand_ = false;
      if (byte == '\\') commandLeft_ = 3;
      if (insideCommand_ || commandLeft_ > 0) {
        letters_.gap();
        if (commandLeft_ > 0) --commandLeft_;
      } else {
        letters_.next(byte);
      }
      return;
    case TextKind::kPlain: letters_.next(byte); return;
  }
}

}  // namespace silpack::text
