#include "core/contexts/plain_text_contexts.h"

#include <algorithm>
#include <array>

#include "core/hash.h"
#include "core/input/history.h"

namespace silpack {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;
using Text = ContextOf<WordState>;

/// The current word so far, and `count` words before it.
template <std::size_t count>
Hash words(const WordState& w) {
  if (!w.insideText()) return std::nullopt;
  uint64_t hash = w.current();
  for (std::size_t age = 1; age <= count; ++age) hash = hashOf({hash, w.previous(age)});
  return hash;
}

/// The current word so far, and two particular earlier words.
template <std::size_t age1, std::size_t age2>
Hash wordsWithGap(const WordState& w) {
  if (!w.insideText()) return std::nullopt;
  return hashOf({w.current(), w.previous(age1), w.previous(age2)});
}

/// The last `count` bytes of the text without the markup in it.
template <std::size_t count>
Hash plainText(const WordState& w) {
  if (!w.insideText() || w.plainText().size() < count) return std::nullopt;
  return History::hashOfEnd(w.plainText(), count);
}

constexpr bool kIgnoreCase = true;

constexpr std::array kContexts = {
    Text{"word", words<0>, kIgnoreCase},
    Text{"word + 1 before", words<1>, kIgnoreCase},
    Text{"word + 2 before", words<2>, kIgnoreCase},
    Text{"word + 3 before", words<3>, kIgnoreCase},
    Text{"word + 4 before", words<4>, kIgnoreCase},
    Text{"word + 2nd before", wordsWithGap<2, 2>, kIgnoreCase},
    Text{"word + 1st and 3rd before", wordsWithGap<1, 3>, kIgnoreCase},
    Text{"word + 2nd and 3rd before", wordsWithGap<2, 3>, kIgnoreCase},

    Text{"last 2 bytes of plain text", plainText<2>, kIgnoreCase},
    Text{"last 3 bytes of plain text", plainText<3>, kIgnoreCase},
    Text{"last 4 bytes of plain text", plainText<4>, kIgnoreCase},
    Text{"last 5 bytes of plain text", plainText<5>, kIgnoreCase},
    Text{"last 6 bytes of plain text", plainText<6>, kIgnoreCase},
    Text{"last 7 bytes of plain text", plainText<7>, kIgnoreCase},
    Text{"last 8 bytes of plain text", plainText<8>, kIgnoreCase},
    Text{"last 10 bytes of plain text", plainText<10>, kIgnoreCase},
    Text{"last 14 bytes of plain text", plainText<14>, kIgnoreCase},

    Text{"word, punctuation before",
         [](const WordState& w) -> Hash {
           if (!w.insideText()) return std::nullopt;
           return hashOf({w.current(), static_cast<std::uint8_t>(w.punctuation()),
                          static_cast<uint64_t>(std::min(w.wordsSincePunctuation(), 6))});
         },
         kIgnoreCase},
    Text{"word, first word of line",
         [](const WordState& w) -> Hash {
           if (!w.insideText()) return std::nullopt;
           return hashOf({w.current(), w.firstWordOfLine()});
         },
         kIgnoreCase},
};

}  // namespace

std::span<const ContextOf<WordState>> plainTextContexts() { return kContexts; }

}  // namespace silpack
