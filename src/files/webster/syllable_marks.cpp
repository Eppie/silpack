#include "files/webster/syllable_marks.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "core/hash.h"
#include "core/symbols/context_mixing_symbol_model.h"
#include "files/webster/markup_codes.h"

namespace silpack::webster {
namespace {

// What may follow each letter: nothing, the end of a syllable, or that with an accent.
constexpr std::string_view kMarks = {"\0*\"`", 4};
constexpr std::uint32_t kNoMark = 0;
constexpr std::uint32_t kMainAccent = 2;

std::uint32_t markNumber(std::uint8_t byte) {
  const std::size_t found = kMarks.find(static_cast<char>(byte), 1);
  return found == std::string_view::npos ? kNoMark : static_cast<std::uint32_t>(found);
}

bool isMarkedElement(std::uint8_t openingTag) {
  return openingTag == webster::openingTag(Element::kHeadword) ||
         openingTag == webster::openingTag(Element::kDerivedWord);
}

/// Letters in lower case. Everything else stays as it is.
std::uint8_t simplify(std::uint8_t byte) {
  if (byte >= 'A' && byte <= 'Z') return byte | 0x20;
  const std::uint8_t letter = plainLetter(byte);
  return letter != 0 ? letter : byte;
}

/// Tells vowels, consonants and other bytes apart.
std::uint64_t kindOf(std::uint8_t letter) {
  if (letter == 0) return 0;
  if (letter < 'a' || letter > 'z') return 1;
  return std::string_view("aeiouy").find(static_cast<char>(letter)) != std::string_view::npos ? 2 : 3;
}

class MarkModel {
 public:
  void beginWord(ByteView word, ByteView following) {
    previousWord_ = std::exchange(word_, {});
    previousMarks_ = std::exchange(marks_, {});
    for (const std::uint8_t byte : word) word_ += static_cast<char>(simplify(byte));
    // The pronunciation often has the same stress and syllable breaks, even when
    // the spelling differs. Count its syllables and keep their marks in order.
    accents_.clear();
    syllable_ = 0;
    if (following.size() > 2 && following[0] == ' ' && following[1] == '(') {
      for (auto byte : following.subspan(2, std::min<std::size_t>(64, following.size() - 2))) {
        if (byte == ')' || isTag(byte)) break;
        if (const auto mark = markNumber(byte)) accents_ += static_cast<char>(mark);
      }
    }
    sinceMark_ = 0;
    hasMainAccent_ = false;
    isLikePrevious_ = true;
  }

  /// Codes the mark after the next letter.
  std::uint32_t code(SymbolCoder& coder, std::uint32_t mark) {
    const std::size_t i = marks_.size();  // the letter before the mark
    isLikePrevious_ = isLikePrevious_ && letter(i) == at(previousWord_, i);
    ++sinceMark_;
    begin(i);
    mark = coder.codeWith(model_, mark);
    marks_ += static_cast<char>(mark);
    if (mark != kNoMark) {
      sinceMark_ = 0;
      ++syllable_;
    }
    if (mark == kMainAccent) hasMainAccent_ = true;
    return mark;
  }

 private:
  static constexpr std::size_t kContexts = 24;

  static std::uint8_t at(const std::string& text, std::size_t i) {
    return i < text.size() ? static_cast<std::uint8_t>(text[i]) : std::uint8_t{0};
  }
  std::uint8_t letter(std::size_t i) const { return at(word_, i); }

  void begin(std::size_t i) {
    const std::string_view word = word_;
    const auto before = [&](std::size_t count) { return i >= count ? letter(i - count) : std::uint8_t{0}; };
    const std::uint64_t around = hashOf({before(1), letter(i), letter(i + 1), letter(i + 2)});
    const std::uint64_t left = std::min<std::size_t>(word.size() - 1 - i, 15);
    const std::uint64_t since = std::min<std::size_t>(sinceMark_, 7);
    const std::uint64_t rest = hashText(word.substr(i + 1));
    const std::uint64_t restAndBefore = hashText(word.substr(i - std::min<std::size_t>(i, 1)));
    std::uint64_t kinds = 0;
    for (std::size_t k = 0; k < 7; ++k)
      kinds = kinds * 4 + kindOf(i + k >= 3 ? letter(i + k - 3) : std::uint8_t{0});
    const std::uint64_t lastMarks =
        hashText(std::string_view(marks_).substr(marks_.size() - std::min<std::size_t>(marks_.size(), 4)));
    const std::uint64_t previous = isLikePrevious_ ? 1u + at(previousMarks_, i) : 0u;
    const bool nextIsLikePrevious = isLikePrevious_ && letter(i + 1) == at(previousWord_, i + 1);

    const std::uint64_t accent = accents_.empty() ? 0 : 1u + at(accents_, syllable_);
    const auto others = std::min<std::size_t>(accents_.size() - std::min(accents_.size(), syllable_), 5);
    const std::array<std::optional<std::uint64_t>, kContexts> contexts = {
        hashOf({letter(i), letter(i + 1), since}),
        around,
        hashOf({before(2), before(1), letter(i), letter(i + 1), letter(i + 2), letter(i + 3)}),
        hashOf({letter(i), letter(i + 1), letter(i + 2), letter(i + 3), hasMainAccent_}),
        hashOf({before(2), before(1), letter(i), letter(i + 1), since}),
        hashOf({rest, letter(i)}),
        hashOf({rest, hasMainAccent_, since}),
        hashOf({restAndBefore, hasMainAccent_}),
        hashText(word.substr(0, i + 2)),
        hashText(word.substr(0, i + 3)),
        hashText(word.substr(0, i + 5)),
        hashOf({hashText(word), i}),
        hashOf({previous, nextIsLikePrevious, letter(i + 1), since}),
        hashOf({previous, nextIsLikePrevious, letter(i + 2) == at(previousWord_, i + 2),
                std::min<std::size_t>(i, 7)}),
        hashOf({since, left, hasMainAccent_, kindOf(letter(i)), kindOf(letter(i + 1))}),
        hashOf({kinds, since, hasMainAccent_}),
        hashOf({kinds, left, hasMainAccent_}),
        hashOf({lastMarks, around}),
        hashOf({accent, left, since}),
        hashOf({accent, kinds, since}),
        hashOf({accent, others, left, hasMainAccent_}),
        hashOf({accent, around}),
        hashOf({accent, since, letter(i), letter(i + 1)}),
        hashOf({accent, hasMainAccent_, left, kinds >> 4}),
    };
    const std::array<std::size_t, 4> mixerContexts = {
        static_cast<std::size_t>((since * 16 + left) * 2 + hasMainAccent_),
        static_cast<std::size_t>(previous * 2 + nextIsLikePrevious),
        static_cast<std::size_t>(kinds >> 4 & 0xFF),
        static_cast<std::size_t>(accent * 6 + others),
    };
    model_.begin(contexts, {}, mixerContexts);
  }

  ContextMixingSymbolModel model_{
      {.bits = 2, .contexts = kContexts, .mixerContextSizes = {256, 10, 256, 30}, .tableBits = 18}};
  std::size_t syllable_ = 0;
  std::string accents_;
  std::string word_;
  std::string marks_;  // one number for each letter so far
  std::string previousWord_;
  std::string previousMarks_;
  std::size_t sinceMark_ = 0;
  bool hasMainAccent_ = false;
  bool isLikePrevious_ = false;
};

}  // namespace

Bytes removeSyllableMarks(ByteView text) {
  Bytes plain;
  plain.reserve(text.size());
  bool isMarked = false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    plain.push_back(text[i]);
    if (isTag(text[i])) {
      isMarked = isMarkedElement(text[i]);
    } else if (isMarked && i + 1 < text.size() && markNumber(text[i + 1]) != kNoMark) {
      ++i;
    }
  }
  return plain;
}

Bytes codeSyllableMarks(SymbolCoder& coder, ByteView plain, ByteView original) {
  Bytes text;
  text.reserve(original.empty() ? plain.size() + plain.size() / 64 : original.size());
  MarkModel model;
  bool isMarked = false;
  for (std::size_t i = 0; i < plain.size(); ++i) {
    text.push_back(plain[i]);
    if (isTag(plain[i])) {
      isMarked = isMarkedElement(plain[i]);
      if (!isMarked) continue;
      const auto rest = plain.subspan(i + 1);
      const auto end = std::find_if(rest.begin(), rest.end(), isTag);
      const auto length = static_cast<std::size_t>(end - rest.begin());
      model.beginWord(rest.first(length), rest.subspan(length + (end != rest.end())));
    } else if (isMarked) {
      const std::uint32_t mark = text.size() < original.size() ? markNumber(original[text.size()]) : kNoMark;
      if (const std::uint32_t coded = model.code(coder, mark); coded != kNoMark) {
        text.push_back(static_cast<std::uint8_t>(kMarks[coded]));
      }
    }
  }
  return text;
}

}  // namespace silpack::webster
