#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/bytes.h"

namespace silpack::webster {

// Tags and special characters are written out in the file, which is plain ASCII. Here, each of
// the frequent ones becomes a single byte above 127. Tags that always come together share one.

Bytes shortenMarkup(ByteView text);
/// Inverse of shortenMarkup().
Bytes expandMarkup(ByteView shortened);

/// The elements of the text. The code for an opening tag is 128 + twice this, and that for the
/// closing tag is one more.
enum class Element : std::uint8_t {
  kHeadword,
  kDefinition,
  kPartOfSpeech,
  kSenseNumber,
  kQuotation,
  kPhrase,  // that contains the headword, such as "led horse" under "led"
  kPhraseDefinition,
  kSubsense,  // (a), (b) and so on
  kPlural,
  kDerivedWord,
  kSung,
  kItem,
  kRow,
  kParagraph,
  // These may be inside of the ones above.
  kGreek,
  kReference,
  kItalic,
  kBold,
  kSubscript,
  kSuperscript,
  kNone,
};
inline constexpr std::size_t kElements = static_cast<std::size_t>(Element::kNone);

constexpr bool isTag(std::uint8_t byte) { return byte >= 128 && byte < 128 + 2 * kElements; }
constexpr bool isOpeningTag(std::uint8_t tag) { return tag % 2 == 0; }
constexpr Element elementOf(std::uint8_t tag) { return static_cast<Element>((tag - 128) / 2); }
constexpr std::uint8_t openingTag(Element element) {
  return static_cast<std::uint8_t>(128 + 2 * static_cast<int>(element));
}
constexpr std::uint8_t closingTag(Element element) { return openingTag(element) + 1; }
constexpr bool isInline(Element element) { return element >= Element::kGreek; }

/// Between two paragraphs. This is how most of them end and begin.
inline constexpr std::uint8_t kNewParagraph = 128 + 2 * kElements;
inline constexpr std::uint8_t kLineBreak = kNewParagraph + 1;

/// For an accented letter, the plain letter in lower case that it is based on. 0 for others.
std::uint8_t plainLetter(std::uint8_t code);

}  // namespace silpack::webster
