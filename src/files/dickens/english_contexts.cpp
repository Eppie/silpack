#include "files/dickens/english_contexts.h"

#include <algorithm>
#include <array>

#include "core/hash.h"

namespace silpack::dickens {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;
using English = ContextOf<EnglishState>;

constexpr bool kIgnoreCase = true;

uint64_t sentencePosition(const EnglishState& s) { return std::min<uint64_t>(s.wordsInSentence(), 4); }

constexpr std::array kContexts = {
    English{"word, follower of 1 word",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.followerOfOne(), 1}); }, kIgnoreCase},
    English{"word, follower of 2 words",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.followerOfTwo(), 2}); }, kIgnoreCase},
    English{"word, word before, gap",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.word(1), s.gap(), 3}); }, kIgnoreCase},
    English{"word, sentence, quotes",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), sentencePosition(s), s.quotes(), 4}); },
            kIgnoreCase},
    English{"word, 6 words before",
            [](const EnglishState& s) -> Hash {
              uint64_t hash = s.current();
              for (std::size_t age = 1; age <= 6; ++age) hash = hashOf({hash, s.word(age)});
              return hash;
            },
            kIgnoreCase},
    English{"word, capitals",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.capitals() & 3, s.gap(), 6}); },
            kIgnoreCase},
    English{"word, 2nd to 4th before",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.word(2), s.word(3), s.word(4), 7}); },
            kIgnoreCase},
    English{"last byte, quotes, sentence",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.lastByte(), s.quotes(), sentencePosition(s), s.letters(), 8});
            }},

    // The classes of words, as encodeWords() codes them.
    English{"word, 2 classes",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.wordClass(1), s.wordClass(2), 9}); }},
    English{"word, 3 classes",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.current(), s.wordClass(1), s.wordClass(2), s.wordClass(3), 10});
            }},
    English{"word, class, 2nd word before",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.wordClass(1), s.word(2), 11}); }},
    English{"word, word before, 2 classes before that",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.current(), s.word(1), s.wordClass(2), s.wordClass(3), 12});
            }},
    English{"word, 5 classes",
            [](const EnglishState& s) -> Hash {
              uint64_t hash = s.current();
              for (std::size_t age = 1; age <= 5; ++age) hash = hashOf({hash, s.wordClass(age)});
              return hashOf({hash, 13});
            }},

    // Spelling of a new word, whatever its class.
    English{"spelling so far",
            [](const EnglishState& s) -> Hash {
              if (s.spelled() == 0) return std::nullopt;
              return hashOf({s.spelling(), 14});
            }},
    English{"last 2 letters, length",
            [](const EnglishState& s) -> Hash {
              if (s.spelled() == 0) return std::nullopt;
              return hashOf({s.lastLetters() & 0xFFFF, std::min<uint64_t>(s.spelled(), 8), 15});
            }},
    English{"last 3 letters, class",
            [](const EnglishState& s) -> Hash {
              if (s.spelled() == 0) return std::nullopt;
              return hashOf({s.lastLetters(), s.currentClass(), 16});
            }},
};

}  // namespace

std::span<const ContextOf<EnglishState>> englishContexts() { return kContexts; }

}  // namespace silpack::dickens
