#include <algorithm>
#include <array>
#include <string>

#include "contexts/context.h"
#include "hash.h"

namespace xmlpack {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;

/// The current word so far, and `count` words before it.
template <std::size_t count>
Hash words(const Document& d) {
  if (!d.xml().insideText()) return std::nullopt;
  uint64_t hash = d.words().current();
  for (std::size_t age = 1; age <= count; ++age) hash = hashOf({hash, d.words().previous(age)});
  return hash;
}

/// The current word so far, and two particular earlier words.
template <std::size_t age1, std::size_t age2>
Hash wordsWithGap(const Document& d) {
  if (!d.xml().insideText()) return std::nullopt;
  return hashOf({d.words().current(), d.words().previous(age1), d.words().previous(age2)});
}

/// The last `count` bytes of the text without the tags in it.
template <std::size_t count>
Hash plainText(const Document& d) {
  if (!d.xml().insideText() || d.words().plainText().size() < count) return std::nullopt;
  return Document::hashOfEnd(d.words().plainText(), count);
}

/// Adds something to the current word.
template <auto extra>
Hash wordAnd(const Document& d) {
  if (!d.xml().insideText()) return std::nullopt;
  return hashOf({d.words().current(), extra(d)});
}

constexpr bool kIgnoreCase = true;

constexpr std::array kContexts = {
    Context{"word", words<0>, kIgnoreCase},
    Context{"word + 1 before", words<1>, kIgnoreCase},
    Context{"word + 2 before", words<2>, kIgnoreCase},
    Context{"word + 3 before", words<3>, kIgnoreCase},
    Context{"word + 4 before", words<4>, kIgnoreCase},
    Context{"word + 2nd before", wordsWithGap<2, 2>, kIgnoreCase},
    Context{"word + 1st and 3rd before", wordsWithGap<1, 3>, kIgnoreCase},
    Context{"word + 2nd and 3rd before", wordsWithGap<2, 3>, kIgnoreCase},

    Context{"last 2 bytes of plain text", plainText<2>, kIgnoreCase},
    Context{"last 3 bytes of plain text", plainText<3>, kIgnoreCase},
    Context{"last 4 bytes of plain text", plainText<4>, kIgnoreCase},
    Context{"last 5 bytes of plain text", plainText<5>, kIgnoreCase},
    Context{"last 6 bytes of plain text", plainText<6>, kIgnoreCase},
    Context{"last 7 bytes of plain text", plainText<7>, kIgnoreCase},
    Context{"last 8 bytes of plain text", plainText<8>, kIgnoreCase},
    Context{"last 10 bytes of plain text", plainText<10>, kIgnoreCase},
    Context{"last 14 bytes of plain text", plainText<14>, kIgnoreCase},

    Context{"word, element, last byte",
            wordAnd<[](const Document& d) { return hashOf({d.xml().openElement(0), d.lastBytes() & 0xFF}); }>},
    Context{"word + 1 before, element, whether at the start",
            wordAnd<[](const Document& d) {
              return hashOf({d.words().previous(1), d.xml().openElement(0), d.xml().valueLength() == 0});
            }>},
    Context{"word + 1 before, last tag",
            wordAnd<[](const Document& d) { return hashOf({d.words().previous(1), d.xml().recentTag(0)}); }>,
            kIgnoreCase},
    Context{"word, column", wordAnd<[](const Document& d) { return std::min<uint64_t>(d.column(), 200) / 4; }>},
    Context{"word, punctuation before",
            wordAnd<[](const Document& d) {
              return hashOf({static_cast<std::uint8_t>(d.words().punctuation()),
                             static_cast<uint64_t>(std::min(d.words().wordsSincePunctuation(), 6))});
            }>,
            kIgnoreCase},
    Context{"word, speaker", wordAnd<[](const Document& d) { return d.values().speaker(); }>, kIgnoreCase},
    Context{"word, first word of line", wordAnd<[](const Document& d) { return d.words().firstWordOfLine(); }>,
            kIgnoreCase},

    Context{"previous word, last 2 bytes",
            [](const Document& d) -> Hash {
              if (!d.xml().insideText()) return std::nullopt;
              return hashOf({d.words().previous(1), d.lastBytes() & 0xFFFF});
            }},
    Context{"lengths of 2 words",
            [](const Document& d) -> Hash {
              if (!d.xml().insideText()) return std::nullopt;
              return hashOf({d.words().letters().size(), d.words().previousLetters().size(), d.lastBytes() & 0xFF,
                             static_cast<std::uint8_t>(d.words().punctuation())});
            }},
    // As in <termref def="dt-element">the element</termref>.
    Context{"word also in attribute",
            [](const Document& d) -> Hash {
              const std::string& letters = d.words().letters();
              if (!d.xml().insideText() || letters.size() < 2) return std::nullopt;
              std::string attribute = d.values().lastAttribute();
              for (char& c : attribute) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c | 0x20);
              }
              const auto found = attribute.find(letters);
              if (found == std::string::npos) return std::nullopt;
              return expect(std::string_view(attribute).substr(found), letters, '<');
            },
            kIgnoreCase},
};

}  // namespace

std::span<const Context> wordContexts() { return kContexts; }

}  // namespace xmlpack
