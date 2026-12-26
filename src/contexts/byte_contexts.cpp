#include <algorithm>
#include <array>

#include "contexts/context.h"
#include "hash.h"

namespace xmlpack {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;

template <int count>
Hash lastBytes(const Document& d) {
  return d.hashOfLast(count);
}

/// The last eight bytes with some of their bits blanked out.
template <uint64_t mask>
Hash masked(const Document& d) {
  return d.lastBytes() & mask;
}

uint64_t lastByte(const Document& d) { return d.lastBytes() & 0xFF; }
uint64_t lastTwoBytes(const Document& d) { return d.lastBytes() & 0xFFFF; }

constexpr std::array kLastBytes = {
    Context{"last 1 byte", lastBytes<1>},    Context{"last 2 bytes", lastBytes<2>},
    Context{"last 3 bytes", lastBytes<3>},   Context{"last 4 bytes", lastBytes<4>},
    Context{"last 5 bytes", lastBytes<5>},   Context{"last 6 bytes", lastBytes<6>},
    Context{"last 7 bytes", lastBytes<7>},   Context{"last 8 bytes", lastBytes<8>},
    Context{"last 10 bytes", lastBytes<10>}, Context{"last 12 bytes", lastBytes<12>},
    Context{"last 16 bytes", lastBytes<16>}, Context{"last 20 bytes", lastBytes<20>},
};

constexpr std::array kPatterns = {
    // Skipping some bytes: the text may differ in just that place.
    Context{"bytes 2-4", masked<0xFFFFFF00>},
    Context{"bytes 2-3", masked<0xFFFF00>},
    Context{"bytes 1 and 3", masked<0xFF00FF>},
    Context{"bytes 3-5", masked<0xFFFFFF0000>},
    // The high bits of a byte say what kind of character it is.
    Context{"kinds of bytes 2-4", masked<0xF0F0F0FF>},
    Context{"kinds of bytes 1-6", masked<0xE0E0E0E0E0E0>},

    Context{"followers of 1 byte",
            [](const Document& d) -> Hash {
              return hashOf({lastByte(d), d.followers().afterOne(d.lastBytes()) & 0xFFFFFF});
            }},
    Context{"followers of 2 bytes",
            [](const Document& d) -> Hash {
              return hashOf({lastTwoBytes(d), d.followers().afterTwo(d.lastBytes()) & 0xFFFF});
            }},
    Context{"more followers of 2 bytes",
            [](const Document& d) -> Hash {
              return hashOf({lastByte(d), d.followers().afterTwo(d.lastBytes())});
            }},
    Context{"followers of 3 bytes",
            [](const Document& d) -> Hash {
              return hashOf({lastTwoBytes(d), d.followers().afterThree(d.lastBytes()) & 0xFFFFFF});
            }},

    Context{"column, last byte",
            [](const Document& d) -> Hash {
              return hashOf({std::min<uint64_t>(d.column(), 200), lastByte(d), d.xml().openElement(0)});
            }},
    Context{"column, line above",
            [](const Document& d) -> Hash {
              return hashOf({std::min<uint64_t>(d.column(), 200), std::min<uint64_t>(d.previousColumn(), 200) / 2,
                             !d.words().letters().empty(), d.xml().openElement(0)});
            }},
    Context{"column, token",
            [](const Document& d) -> Hash {
              return hashOf({std::min<uint64_t>(d.column(), 255), d.token(0)});
            }},

    Context{"token, last byte", [](const Document& d) -> Hash { return hashOf({d.token(0), lastByte(d)}); }},
    Context{"2 tokens, last byte",
            [](const Document& d) -> Hash { return hashOf({d.token(0), d.token(1), lastByte(d)}); }},
    Context{"3 tokens", [](const Document& d) -> Hash { return hashOf({d.token(0), d.token(1), d.token(2)}); }},
    Context{"previous token, last 2 bytes",
            [](const Document& d) -> Hash { return hashOf({d.token(1), lastTwoBytes(d)}); }},

    Context{"kind of file, last 2 bytes",
            [](const Document& d) -> Hash {
              return hashOf({static_cast<uint64_t>(d.tar().fileKind()), lastTwoBytes(d)});
            }},
    Context{"part", [](const Document& d) -> Hash {
              return hashOf({d.xml().insideText(), d.xml().insideAttribute()});
            }},
};

}  // namespace

std::span<const Context> lastBytesContexts() { return kLastBytes; }
std::span<const Context> patternContexts() { return kPatterns; }

}  // namespace xmlpack
