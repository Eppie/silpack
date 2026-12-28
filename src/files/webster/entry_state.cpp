#include "files/webster/entry_state.h"

#include <algorithm>
#include <utility>

#include "core/hash.h"

namespace silpack::webster {

void SpellingGuide::next(std::string_view model, std::uint8_t letter) {
  constexpr std::uint32_t kRecordLimit = 1 << 5;
  constexpr std::size_t kMaxSkipped = 3;
  bool isRight = letterAt(model, position_) == letter;
  if (isRight) {
    ++position_;
  } else {
    // Some letters of the model may be missing here. Otherwise, take this one as a substitute.
    std::size_t skipped = 1;
    while (skipped <= kMaxSkipped && letterAt(model, position_ + skipped) != letter) ++skipped;
    position_ += skipped <= kMaxSkipped ? skipped + 1 : 1;
  }
  record_ = record_ << 1 | isRight;
  if (record_ >= kRecordLimit * 2) record_ = (record_ & (kRecordLimit - 1)) | kRecordLimit;
}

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

void EntryState::endWord() {
  if (words_.length() > 0) {
    if (inlineElement_ != Element::kNone) foreignWord_ = words_.letters();
    if (knownWords_ && element_ != Element::kHeadword) knownWords_->add(words_.letters());
  }
  words_.endWord();
  likeHeadword_.beginWord();
  likeEarlierHeadword_.beginWord();
  likeForeignWord_.beginWord();
}

void EntryState::takeTag(std::uint8_t tag) {
  endWord();
  if (tag == kNewParagraph) {
    element_ = inlineElement_ = Element::kNone;
    insideBrackets_ = insideParentheses_ = false;
    tagsOfParagraph_ = 0;
    paragraphKind_ = 0;
    italicsSeen_ = 0;
    words_.startSentence();
    return;
  }
  const Element element = elementOf(tag);
  if (paragraphKind_ == 0) paragraphKind_ = tag;
  if (tag == closingTag(Element::kHeadword)) endHeadword();
  if (tag == closingTag(Element::kPartOfSpeech)) partOfSpeech_ = sinceTag_;
  if (isInline(element)) {
    if (tag == closingTag(Element::kItalic) && italicsSeen_ < 3) ++italicsSeen_;
    inlineElement_ = isOpeningTag(tag) ? element : Element::kNone;
    return;
  }
  element_ = isOpeningTag(tag) ? element : Element::kNone;
  inlineElement_ = Element::kNone;
  italicsSeen_ = 0;
  words_.startSentence();
  if (tag == openingTag(Element::kHeadword)) beginHeadword();
}

void EntryState::beginHeadword() {
  previousMarkedHeadword_ = std::exchange(markedHeadword_, {});
  if (headword_ != earlierHeadword_) earlierHeadword_ = headword_;
  headword_.clear();
  isLikePrevious_ = true;
  subject_ = 0;
  foreignWord_.clear();
  if (knownWords_) nextKnownWord_ = knownWords_->findAfter(previousHeadword_, {});
}

void EntryState::endHeadword() {
  constexpr std::size_t kEnding = 4;
  previousHeadword_ = headword_;
  if (knownWords_) knownWords_->add(headword_);
  headwordEnding_ =
      hashText(std::string_view(headword_).substr(headword_.size() - std::min(kEnding, headword_.size())));
}

void EntryState::takeText(std::uint8_t byte) {
  const std::uint8_t letter = asLetter(byte);
  if (element_ == Element::kHeadword) {
    if (letter != 0) {
      headword_ += static_cast<char>(letter);
      if (knownWords_) nextKnownWord_ = knownWords_->findAfter(previousHeadword_, headword_);
    }
    const std::size_t at = markedHeadword_.size();
    if (at >= previousMarkedHeadword_.size() || previousMarkedHeadword_[at] != static_cast<char>(byte))
      isLikePrevious_ = false;
    markedHeadword_ += static_cast<char>(byte);
  }
  if (letter != 0) {
    likeHeadword_.next(headword_, letter);
    likeEarlierHeadword_.next(earlierHeadword_, letter);
    likeForeignWord_.next(foreignWord_, letter);
    words_.letter(letter);
  } else if (!(isSyllableMark(byte) && words_.length() > 0)) {
    if (insideBrackets_ && inlineElement_ == Element::kNone && byte == '.' && words_.length() > 0)
      language_ = words_.current();
    if (paragraphKind_ == 0 && words_.length() > 0) paragraphKind_ = words_.current();
    endWord();
    words_.separator(byte);
  }
  if (byte == '[') insideBrackets_ = true;
  if (byte == ']') insideBrackets_ = false;
  if (byte == '(') insideParentheses_ = true;
  if (byte == ')') {
    insideParentheses_ = false;
    if (inlineElement_ == Element::kItalic && element_ == Element::kNone)
      subject_ = recentSubject_ = sinceTag_;
  }
  if (byte != ' ' || (!plainText_.empty() && plainText_.back() != ' ')) plainText_.push_back(byte);
}

}  // namespace silpack::webster
