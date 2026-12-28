#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>

#include "core/bytes.h"
#include "core/input/english_words.h"
#include "core/input/history.h"
#include "files/webster/markup_codes.h"

namespace silpack::webster {

// All words so far in alphabetical order. As the headwords are in that order too, the next one
// is often a word that was mentioned before and comes soon after the last headword.
class WordList {
 public:
  void add(const std::string& word) { words_.insert(word); }

  /// The first word after `last` that starts with `start`, or an empty one if there is none.
  std::string_view findAfter(std::string_view last, std::string_view start) const {
    const auto found = last < start ? words_.lower_bound(start) : words_.upper_bound(last);
    return found != words_.end() && std::string_view(*found).starts_with(start) ? std::string_view(*found)
                                                                                : std::string_view{};
  }

 private:
  std::set<std::string, std::less<>> words_;
};

// Expects a word to be spelled like another one, except for a few letters: "lecherie" like
// "lecher", or "l&eacute;cher". Keeps track of where in the other word we are.
class SpellingGuide {
 public:
  /// Starts another word. The model may change between words, but not within one.
  void beginWord() { *this = SpellingGuide(); }

  /// Takes in a letter of the word, where `model` is the word that it may be like.
  void next(std::string_view model, std::uint8_t letter);

  /// The letter to expect, and the one after it. 0 at the end of the model.
  static std::uint8_t letterAt(std::string_view model, std::size_t position) {
    return position < model.size() ? static_cast<std::uint8_t>(model[position]) : std::uint8_t{0};
  }
  std::size_t position() const { return position_; }
  /// Which of the last few letters were as expected, one bit each after a leading 1.
  std::uint32_t record() const { return record_; }

 private:
  std::size_t position_ = 0;
  std::uint32_t record_ = 1;
};

// Everything that the contexts may want to know about the entry of the dictionary that we are
// in, and about the text before it.
class EntryState {
 public:
  /// `history` must outlive this object.
  /// Only the separate heading stream needs a list of words in sorted order.
  explicit EntryState(const History& history, WordList* knownWords = nullptr)
      : history_(&history), knownWords_(knownWords) {}

  /// Becomes a copy of another state, except that it follows a history of its own.
  void continueFrom(const EntryState& other) {
    const History* const own = history_;
    *this = other;
    history_ = own;
  }

  /// Takes in the byte that the history just took in.
  void next(std::uint8_t byte);

  const History& history() const { return *history_; }
  const EnglishWords& words() const { return words_; }

  /// The elements we are in, or kNone.
  Element element() const { return element_; }
  Element inlineElement() const { return inlineElement_; }
  /// How often there has been something in italics in this element, up to 3. A quotation has the
  /// headword in italics once.
  std::size_t italicsSeen() const { return italicsSeen_; }
  /// Whether we are in square brackets, which is mostly the etymology.
  bool insideBrackets() const { return insideBrackets_; }
  /// All of this in one number, less than kPlaces.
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

  const History* history_;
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
