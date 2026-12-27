#include "files/webster/entry_contexts.h"

#include <algorithm>
#include <array>

#include "core/hash.h"

namespace silpack::webster {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;
using Entry = ContextOf<EntryState>;

/// The last `count` tags, and everything since.
template <std::size_t count>
Hash tags(const EntryState& s) {
  return hashOf({s.sinceTag(), s.tags(count)});
}

/// The place in the entry, and the last `count` bytes.
template <std::size_t count>
Hash placeAndLastBytes(const EntryState& s) {
  return hashOf({s.place(), s.history().lastBytes() & ((uint64_t{1} << count * 8) - 1)});
}

/// The text without the markup.
template <std::size_t count>
Hash plainText(const EntryState& s) {
  return History::hashOfEnd(s.plainText(), count);
}

/// What to expect if the word goes on like `model`, and how well that worked so far.
Hash likeWord(const SpellingGuide& guide, std::string_view model, uint64_t extra) {
  return hashOf({SpellingGuide::letterAt(model, guide.position()),
                 SpellingGuide::letterAt(model, guide.position() + 1), guide.record(), extra});
}

/// The word so far, together with something about the entry.
template <auto extra>
Hash wordAnd(const EntryState& s) {
  return hashOf({s.words().current(), extra(s)});
}

constexpr bool kIgnoreCase = true;

constexpr std::array kContexts = {
    Entry{"2 tags", tags<2>},
    Entry{"4 tags", tags<4>},
    Entry{"6 tags", tags<6>},
    Entry{"tags of the paragraph",
          [](const EntryState& s) -> Hash { return hashOf({s.sinceTag(), s.tagsOfParagraph(), 1}); }},
    Entry{"place, last byte", placeAndLastBytes<1>},
    Entry{"place, last 2 bytes", placeAndLastBytes<2>},
    Entry{"place, last 3 bytes", placeAndLastBytes<3>},
    Entry{"place, word",
          [](const EntryState& s) -> Hash { return hashOf({s.place(), s.words().current(), 2}); },
          kIgnoreCase},
    Entry{"place, word, word before",
          [](const EntryState& s) -> Hash {
            return hashOf({s.place(), s.words().current(), s.words().previous(1), 3});
          },
          kIgnoreCase},
    Entry{"subject, word",
          [](const EntryState& s) -> Hash { return hashOf({s.subject(), s.words().current(), 4}); },
          kIgnoreCase},
    Entry{"headword like the one before",
          [](const EntryState& s) -> Hash {
            if (s.element() != Element::kHeadword) return std::nullopt;
            const std::size_t at = s.headwordLength();
            const std::string_view previous = s.previousHeadword();
            const auto byteAt = [&](std::size_t i) {
              return i < previous.size() ? static_cast<std::uint8_t>(previous[i]) : 0u;
            };
            return hashOf(
                {s.isLikePreviousHeadword(), byteAt(at), byteAt(at + 1), std::min<std::size_t>(at, 12)});
          }},
    Entry{"headword again",
          [](const EntryState& s) -> Hash {
            if (s.element() == Element::kHeadword) return std::nullopt;
            return expect(s.headword(), s.words().letters(), ' ', s.place());
          },
          kIgnoreCase},
    Entry{
        "headword, word",
        [](const EntryState& s) -> Hash { return hashOf({hashText(s.headword()), s.words().current(), 5}); },
        kIgnoreCase},
    Entry{"spelled like the headword",
          [](const EntryState& s) -> Hash {
            if (s.element() == Element::kHeadword) return std::nullopt;
            return likeWord(s.likeHeadword(), s.headword(), s.place());
          },
          kIgnoreCase},
    Entry{"spelled like the headword, last byte",
          [](const EntryState& s) -> Hash {
            if (s.element() == Element::kHeadword) return std::nullopt;
            return likeWord(s.likeHeadword(), s.headword(), s.history().lastBytes() & 0xFF);
          },
          kIgnoreCase},
    Entry{
        "spelled like the foreign word",
        [](const EntryState& s) -> Hash { return likeWord(s.likeForeignWord(), s.foreignWord(), s.place()); },
        kIgnoreCase},
    Entry{"spelled like both",
          [](const EntryState& s) -> Hash {
            return hashOf({SpellingGuide::letterAt(s.headword(), s.likeHeadword().position()),
                           SpellingGuide::letterAt(s.foreignWord(), s.likeForeignWord().position()),
                           s.likeHeadword().record() & 7, s.likeForeignWord().record() & 7,
                           s.history().lastBytes() & 0xFF});
          },
          kIgnoreCase},
    Entry{"spelled like the headword before",
          [](const EntryState& s) -> Hash {
            if (s.element() == Element::kHeadword) return std::nullopt;
            return likeWord(s.likeEarlierHeadword(), s.earlierHeadword(), s.place());
          },
          kIgnoreCase},
    // As in "Proceeding" after "p. pr.".
    Entry{"spelled like the headword, part of speech",
          [](const EntryState& s) -> Hash {
            if (s.element() == Element::kHeadword) return std::nullopt;
            return hashOf({SpellingGuide::letterAt(s.headword(), s.likeHeadword().position()),
                           s.likeHeadword().record() & 3, s.partOfSpeech(), s.history().lastBytes() & 0xFF,
                           static_cast<uint64_t>(s.inlineElement())});
          },
          kIgnoreCase},
    Entry{"word as headword",
          [](const EntryState& s) -> Hash {
            if (s.element() != Element::kHeadword && s.inlineElement() != Element::kReference)
              return std::nullopt;
            return s.sinceTag();
          },
          kIgnoreCase},
    Entry{"italics so far, last byte",
          [](const EntryState& s) -> Hash {
            return hashOf(
                {s.italicsSeen(), s.place(), s.history().lastBytes() & 0xFF, s.words().previous(1), 10});
          }},
    Entry{"italics so far, word",
          wordAnd<[](const EntryState& s) { return hashOf({s.italicsSeen(), s.place(), 11}); }>, kIgnoreCase},
    Entry{"next known word",
          [](const EntryState& s) -> Hash {
            if (s.element() != Element::kHeadword) return std::nullopt;
            const std::size_t at = s.headword().size();
            return hashOf({SpellingGuide::letterAt(s.nextKnownWord(), at),
                           SpellingGuide::letterAt(s.nextKnownWord(), at + 1), s.isLikePreviousHeadword(),
                           s.history().lastBytes() & 0xFF});
          },
          kIgnoreCase},
    Entry{"word, language", wordAnd<[](const EntryState& s) {
            return hashOf({s.language(), s.insideBrackets(), static_cast<uint64_t>(s.inlineElement()), 1});
          }>,
          kIgnoreCase},
    Entry{"last 3 bytes, language",
          [](const EntryState& s) -> Hash {
            return hashOf({s.history().lastBytes() & 0xFFFFFF, s.insideBrackets() ? s.language() : 0, 2});
          }},
    Entry{"word, ending of headword, word before", wordAnd<[](const EntryState& s) {
            return hashOf({s.headwordEnding(), s.words().previous(1), s.place(), 3});
          }>,
          kIgnoreCase},
    Entry{"word, ending of headword, place in definition", wordAnd<[](const EntryState& s) {
            return hashOf(
                {s.headwordEnding(), std::min<std::size_t>(s.words().wordsInSentence(), 6), s.place(), 4});
          }>,
          kIgnoreCase},
    Entry{"word, part of speech, place in definition", wordAnd<[](const EntryState& s) {
            return hashOf(
                {s.partOfSpeech(), std::min<std::size_t>(s.words().wordsInSentence(), 6), s.place(), 5});
          }>,
          kIgnoreCase},
    Entry{"word, kind of paragraph", wordAnd<[](const EntryState& s) {
            return hashOf({s.paragraphKind(), s.place(), s.words().punctuation(), 6});
          }>,
          kIgnoreCase},
    Entry{"last 2 bytes, kind of paragraph",
          [](const EntryState& s) -> Hash {
            return hashOf({s.history().lastBytes() & 0xFFFF, s.paragraphKind(), s.place(), 7});
          }},
    Entry{"last 3 bytes of plain text", plainText<3>, kIgnoreCase},
    Entry{"last 4 bytes of plain text", plainText<4>, kIgnoreCase},
    Entry{"last 5 bytes of plain text", plainText<5>, kIgnoreCase},
    Entry{"last 6 bytes of plain text", plainText<6>, kIgnoreCase},
    Entry{"subject, word, word before",
          [](const EntryState& s) -> Hash {
            return hashOf({s.subject(), s.words().current(), s.words().previous(1), 12});
          },
          kIgnoreCase},
    Entry{"recent subject, word",
          [](const EntryState& s) -> Hash {
            return hashOf({s.recentSubject(), s.subject() != 0, s.words().current(), 13});
          },
          kIgnoreCase},
    Entry{"word + stems of 2 words before",
          [](const EntryState& s) -> Hash {
            return hashOf({s.words().current(), s.words().stem(1), s.words().stem(2), 14});
          },
          kIgnoreCase},
    Entry{"word + stem before, place",
          [](const EntryState& s) -> Hash {
            return hashOf({s.words().current(), s.words().stem(1), s.place(), 15});
          },
          kIgnoreCase},
    Entry{"start of the headword, word",
          [](const EntryState& s) -> Hash {
            return hashOf({hashText(s.headword().substr(0, 5)), s.words().current(), 16});
          },
          kIgnoreCase},
    Entry{"word, part of speech, word before",
          [](const EntryState& s) -> Hash {
            return hashOf({s.partOfSpeech(), s.words().current(), s.words().previous(1), 17});
          },
          kIgnoreCase},
};

}  // namespace

std::span<const ContextOf<EntryState>> entryContexts() { return kContexts; }

}  // namespace silpack::webster
