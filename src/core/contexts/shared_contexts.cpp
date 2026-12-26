#include <algorithm>
#include <array>

#include "core/contexts/shared_contexts.h"
#include "core/hash.h"

namespace silpack {

std::optional<std::uint64_t> expect(std::string_view whole, std::string_view soFar, char terminator,
                                    std::uint64_t field) {
  if (!whole.starts_with(soFar)) return std::nullopt;
  constexpr std::size_t kMaxAgreement = 6;
  const char next = soFar.size() < whole.size() ? whole[soFar.size()] : terminator;
  return hashOf({field, static_cast<std::uint8_t>(next), std::min(soFar.size(), kMaxAgreement)});
}

namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;
using Shared = ContextOf<History>;

template <int count>
Hash lastBytes(const History& h) {
  return h.hashOfLast(count);
}

/// The last eight bytes with some of their bits blanked out.
template <uint64_t mask>
Hash masked(const History& h) {
  return h.lastBytes() & mask;
}

uint64_t lastByte(const History& h) { return h.lastBytes() & 0xFF; }
uint64_t lastTwoBytes(const History& h) { return h.lastBytes() & 0xFFFF; }

constexpr std::array kLastBytes = {
    Shared{"last 1 byte", lastBytes<1>},    Shared{"last 2 bytes", lastBytes<2>},
    Shared{"last 3 bytes", lastBytes<3>},   Shared{"last 4 bytes", lastBytes<4>},
    Shared{"last 5 bytes", lastBytes<5>},   Shared{"last 6 bytes", lastBytes<6>},
    Shared{"last 7 bytes", lastBytes<7>},   Shared{"last 8 bytes", lastBytes<8>},
    Shared{"last 10 bytes", lastBytes<10>}, Shared{"last 12 bytes", lastBytes<12>},
    Shared{"last 16 bytes", lastBytes<16>}, Shared{"last 20 bytes", lastBytes<20>},
};

constexpr std::array kPatterns = {
    // Skipping some bytes: the text may differ in just that place.
    Shared{"bytes 2-4", masked<0xFFFFFF00>},
    Shared{"bytes 2-3", masked<0xFFFF00>},
    Shared{"bytes 1 and 3", masked<0xFF00FF>},
    Shared{"bytes 3-5", masked<0xFFFFFF0000>},
    // The high bits of a byte say what kind of character it is.
    Shared{"kinds of bytes 2-4", masked<0xF0F0F0FF>},
    Shared{"kinds of bytes 1-6", masked<0xE0E0E0E0E0E0>},

    Shared{"followers of 1 byte",
           [](const History& h) -> Hash {
             return hashOf({lastByte(h), h.followers().afterOne(h.lastBytes()) & 0xFFFFFF});
           }},
    Shared{"followers of 2 bytes",
           [](const History& h) -> Hash {
             return hashOf({lastTwoBytes(h), h.followers().afterTwo(h.lastBytes()) & 0xFFFF});
           }},
    Shared{"more followers of 2 bytes",
           [](const History& h) -> Hash {
             return hashOf({lastByte(h), h.followers().afterTwo(h.lastBytes())});
           }},
    Shared{"followers of 3 bytes",
           [](const History& h) -> Hash {
             return hashOf({lastTwoBytes(h), h.followers().afterThree(h.lastBytes()) & 0xFFFFFF});
           }},

    Shared{
        "column, token",
        [](const History& h) -> Hash { return hashOf({std::min<uint64_t>(h.column(), 255), h.token(0)}); }},

    Shared{"token, last byte", [](const History& h) -> Hash { return hashOf({h.token(0), lastByte(h)}); }},
    Shared{"2 tokens, last byte",
           [](const History& h) -> Hash { return hashOf({h.token(0), h.token(1), lastByte(h)}); }},
    Shared{"3 tokens", [](const History& h) -> Hash { return hashOf({h.token(0), h.token(1), h.token(2)}); }},
    Shared{"previous token, last 2 bytes",
           [](const History& h) -> Hash { return hashOf({h.token(1), lastTwoBytes(h)}); }},
    Shared{"nothing", [](const History&) -> Hash { return 0; }},
};

}  // namespace

std::span<const ContextOf<History>> lastBytesContexts() { return kLastBytes; }
std::span<const ContextOf<History>> patternContexts() { return kPatterns; }

}  // namespace silpack
