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
    Entry{"last 3 bytes of plain text", plainText<3>, kIgnoreCase},
    Entry{"last 4 bytes of plain text", plainText<4>, kIgnoreCase},
    Entry{"last 5 bytes of plain text", plainText<5>, kIgnoreCase},
    Entry{"last 6 bytes of plain text", plainText<6>, kIgnoreCase},
};

}  // namespace

std::span<const ContextOf<EntryState>> entryContexts() { return kContexts; }

}  // namespace silpack::webster
