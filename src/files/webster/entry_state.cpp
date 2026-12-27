#include "files/webster/entry_state.h"

#include <utility>

#include "core/hash.h"

namespace silpack::webster {
namespace {

/// The plain letter in lower case, or 0 for any other byte.
std::uint8_t asLetter(std::uint8_t byte) {
  if (byte >= 128) return plainLetter(byte);
  const auto lower = static_cast<std::uint8_t>(byte | 0x20);
  return lower >= 'a' && lower <= 'z' ? lower : std::uint8_t{0};
}

/// The marks between the syllables of a headword.
bool isSyllableMark(std::uint8_t byte) { return byte == '*' || byte == '"' || byte == '`' || byte == '\''; }

}  // namespace

std::size_t EntryState::place() const {
  const auto element = static_cast<std::size_t>(element_);
  const std::size_t inlined = inlineElement_ == Element::kNone        ? 0
                              : inlineElement_ == Element::kItalic    ? 1
                              : inlineElement_ == Element::kReference ? 2
                                                                      : 3;
  return (element * 4 + inlined) * 4 + insideBrackets_ * 2 + insideParentheses_;
}

std::uint64_t EntryState::tags(std::size_t count) const {
  return count >= kMaxTags ? recentTags_ : recentTags_ & ((std::uint64_t{1} << count * 8) - 1);
}

void EntryState::next(std::uint8_t byte) {
  if (byte == kNewParagraph || isTag(byte)) {
    takeTag(byte);
    recentTags_ = recentTags_ << 8 | byte;
    tagsOfParagraph_ = hashOf({tagsOfParagraph_, byte});
    sinceTag_ = 0;
    lengthSinceTag_ = 0;
  } else {
    takeText(byte);
    sinceTag_ = hashOf({sinceTag_, byte});
    ++lengthSinceTag_;
  }
}

void EntryState::takeTag(std::uint8_t tag) {
  words_.endWord();
  if (tag == kNewParagraph) {
    element_ = inlineElement_ = Element::kNone;
    insideBrackets_ = insideParentheses_ = false;
    tagsOfParagraph_ = 0;
    words_.startSentence();
    return;
  }
  const Element element = elementOf(tag);
  if (isInline(element)) {
    inlineElement_ = isOpeningTag(tag) ? element : Element::kNone;
    return;
  }
  element_ = isOpeningTag(tag) ? element : Element::kNone;
  inlineElement_ = Element::kNone;
  words_.startSentence();
  if (tag == 128 + 2 * static_cast<int>(Element::kHeadword)) beginHeadword();
}

void EntryState::beginHeadword() {
  previousMarkedHeadword_ = std::exchange(markedHeadword_, {});
  headword_.clear();
  isLikePrevious_ = true;
  subject_ = 0;
}

void EntryState::takeText(std::uint8_t byte) {
  const std::uint8_t letter = asLetter(byte);
  if (element_ == Element::kHeadword) {
    if (letter != 0) headword_ += static_cast<char>(letter);
    const std::size_t at = markedHeadword_.size();
    if (at >= previousMarkedHeadword_.size() || previousMarkedHeadword_[at] != static_cast<char>(byte))
      isLikePrevious_ = false;
    markedHeadword_ += static_cast<char>(byte);
  }
  if (letter != 0) {
    words_.letter(letter);
  } else if (!(isSyllableMark(byte) && words_.length() > 0)) {
    words_.separator(byte);
  }
  if (byte == '[') insideBrackets_ = true;
  if (byte == ']') insideBrackets_ = false;
  if (byte == '(') insideParentheses_ = true;
  if (byte == ')') {
    insideParentheses_ = false;
    if (inlineElement_ == Element::kItalic && element_ == Element::kNone) subject_ = sinceTag_;
  }
  if (byte != ' ' || (!plainText_.empty() && plainText_.back() != ' ')) plainText_.push_back(byte);
}

}  // namespace silpack::webster
