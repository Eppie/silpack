#include "core/contexts/english_contexts.h"

#include <algorithm>
#include <array>

#include "core/hash.h"

namespace silpack {
namespace {

using Hash = std::optional<std::uint64_t>;
using English = ContextOf<EnglishWords>;

/// The word so far, and `count` words before it.
template <std::size_t count>
Hash words(const EnglishWords& w) {
  std::uint64_t hash = w.current();
  for (std::size_t age = 1; age <= count; ++age) hash = hashOf({hash, w.previous(age)});
  return hash;
}

/// The word so far, and one or two particular earlier words.
template <std::size_t age1, std::size_t age2 = age1>
Hash wordsWithGap(const EnglishWords& w) {
  return hashOf({w.current(), age1, w.previous(age1), w.previous(age2)});
}

constexpr bool kIgnoreCase = true;

constexpr std::array kContexts = {
    English{"word", words<0>, kIgnoreCase},
    English{"word + 1 before", words<1>, kIgnoreCase},
    English{"word + 2 before", words<2>, kIgnoreCase},
    English{"word + 3 before", words<3>, kIgnoreCase},
    English{"word + 2nd before", wordsWithGap<2>, kIgnoreCase},
    English{"word + 3rd before", wordsWithGap<3>, kIgnoreCase},
    English{"word + 1st and 3rd before", wordsWithGap<1, 3>, kIgnoreCase},
    English{"word + 2nd and 3rd before", wordsWithGap<2, 3>, kIgnoreCase},
    English{"word + followers of 1 word",
            [](const EnglishWords& w) -> Hash { return hashOf({w.current(), w.followersOfOne(), 1}); },
            kIgnoreCase},
    English{"word + followers of 2 words",
            [](const EnglishWords& w) -> Hash {
              return hashOf({w.current(), w.followersOfTwo(), w.previous(1), 2});
            },
            kIgnoreCase},
    English{"word + endings of 2 words",
            [](const EnglishWords& w) -> Hash { return hashOf({w.current(), w.ending(1), w.ending(2), 3}); },
            kIgnoreCase},
    English{
        "word + ending, word before",
        [](const EnglishWords& w) -> Hash { return hashOf({w.current(), w.ending(1), w.previous(2), 4}); },
        kIgnoreCase},
    English{"word, punctuation before",
            [](const EnglishWords& w) -> Hash {
              return hashOf(
                  {w.current(), w.punctuation(), std::min<std::size_t>(w.wordsSincePunctuation(), 6), 5});
            },
            kIgnoreCase},
    English{"word, first of sentence",
            [](const EnglishWords& w) -> Hash { return hashOf({w.current(), w.firstOfSentence(), 6}); },
            kIgnoreCase},
    English{"recent letter, how long ago",
            [](const EnglishWords& w) -> Hash {
              return hashOf({w.recentLetter(), w.recentDistance(), std::min<std::size_t>(w.length(), 8), 11});
            },
            kIgnoreCase},
    English{"recent letter, last letter",
            [](const EnglishWords& w) -> Hash {
              return hashOf({w.recentLetter(), w.recentDistance() / 2,
                             w.length() > 0 ? static_cast<std::uint8_t>(w.letters().back()) : 0u,
                             w.length() > 3, 12});
            },
            kIgnoreCase},
};

}  // namespace

std::span<const ContextOf<EnglishWords>> englishContexts() { return kContexts; }

}  // namespace silpack
