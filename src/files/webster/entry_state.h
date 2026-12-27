#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/bytes.h"
#include "core/input/english_words.h"
#include "core/input/history.h"
#include "files/webster/markup_codes.h"
#include "files/webster/spelling_guide.h"
#include "files/webster/word_list.h"

namespace silpack::webster {

// Everything that the contexts may want to know about the entry of the dictionary that we are
// in, and about the text before it.
class EntryState {
 public:
  /// `history` must outlive this object.
  /// Only the separate heading stream needs a list of words in sorted order.
  explicit EntryState(const History& history, WordList* knownWords = nullptr)
      : history_(history), knownWords_(knownWords) {}

  /// Takes in the byte that the history just took in.
  void next(std::uint8_t byte);

  const History& history() const { return history_; }
  const EnglishWords& words() const { return words_; }

  /// The elements we are in, or kNone.
  Element element() const { return element_; }
  Element inlineElement() const { return inlineElement_; }
  /// Whether we are in square brackets, which is mostly the etymology.
  /// How often there has been something in italics in this element, up to 3. A quotation has the
  /// headword in italics once.
  std::size_t italicsSeen() const { return italicsSeen_; }
  bool insideBrackets() const { return insideBrackets_; }
  bool insideParentheses() const { return insideParentheses_; }
  /// The above in one number, less than kPlaces.
  std::size_t place() const;
  static constexpr std::size_t kPlaces = (kElements + 1) * 16;

  /// Hash of the tags so far: of the latest few (at most kMaxTags), and of all in the paragraph.
  std::uint64_t tags(std::size_t count) const;
  static constexpr std::size_t kMaxTags = 8;
  std::uint64_t tagsOfParagraph() const { return tagsOfParagraph_; }
  /// Hash of what came since the last tag, and how much that is.
  std::uint64_t sinceTag() const { return sinceTag_; }
  std::size_t lengthSinceTag() const { return lengthSinceTag_; }

  /// The headword without accents and hyphens, in lower case, as far as it is known.
  std::string_view headword() const { return headword_; }
  /// The one before it, with everything in it.
  std::string_view previousHeadword() const { return previousMarkedHeadword_; }
  /// Whether it has been the same as the current one so far.
  bool isLikePreviousHeadword() const { return isLikePrevious_; }
  std::size_t headwordLength() const { return markedHeadword_.size(); }

  /// Hash of its last few letters. They hint at how the definition begins.
  std::uint64_t headwordEnding() const { return headwordEnding_; }
  /// How the current word follows the spelling of the headword.
  const SpellingGuide& likeHeadword() const { return likeHeadword_; }
  /// The headword before this one, and how the current word follows its spelling.
  std::string_view earlierHeadword() const { return earlierHeadword_; }
  const SpellingGuide& likeEarlierHeadword() const { return likeEarlierHeadword_; }
  /// The latest word in italics or small capitals that ended, and how the current one follows it.
  std::string_view foreignWord() const { return foreignWord_; }
  const SpellingGuide& likeForeignWord() const { return likeForeignWord_; }
  /// While reading a headword: the next known word in alphabetical order.
  std::string_view nextKnownWord() const { return nextKnownWord_; }

  /// Hash of the latest part of speech, such as "v. t.".
  std::uint64_t partOfSpeech() const { return partOfSpeech_; }
  /// Hash of the latest abbreviation in brackets, which is mostly a language.
  std::uint64_t language() const { return language_; }
  /// The first word of the paragraph outside of any element, such as "Syn", or a sign.
  std::uint64_t paragraphKind() const { return paragraphKind_; }

  /// Hash of the field of knowledge that the sense belongs to, such as "(Bot.)".
  std::uint64_t subject() const { return subject_; }
  /// The latest such field, in this entry or an earlier one.
  std::uint64_t recentSubject() const { return recentSubject_; }

  /// The text without the markup.
  const Bytes& plainText() const { return plainText_; }

 private:
  void takeTag(std::uint8_t tag);
  void takeText(std::uint8_t byte);
  void beginHeadword();
  void endHeadword();
  void endWord();

  const History& history_;
  EnglishWords words_;
  Element element_ = Element::kNone;
  Element inlineElement_ = Element::kNone;
  std::size_t italicsSeen_ = 0;
  bool insideBrackets_ = false;
  bool insideParentheses_ = false;

  std::uint64_t recentTags_ = 0;  // one byte each
  std::uint64_t tagsOfParagraph_ = 0;
  std::uint64_t sinceTag_ = 0;
  std::size_t lengthSinceTag_ = 0;

  std::string headword_;
  std::string markedHeadword_;
  std::string previousMarkedHeadword_;
  bool isLikePrevious_ = false;
  std::string previousHeadword_;
  std::uint64_t headwordEnding_ = 0;
  SpellingGuide likeHeadword_;
  std::string earlierHeadword_;
  SpellingGuide likeEarlierHeadword_;
  std::string foreignWord_;
  SpellingGuide likeForeignWord_;
  WordList* knownWords_;
  std::string_view nextKnownWord_;

  std::uint64_t partOfSpeech_ = 0;
  std::uint64_t language_ = 0;
  std::uint64_t paragraphKind_ = 0;
  std::uint64_t subject_ = 0;
  std::uint64_t recentSubject_ = 0;
  Bytes plainText_;
};

}  // namespace silpack::webster
