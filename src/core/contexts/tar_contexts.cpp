#include "core/contexts/tar_contexts.h"

#include <array>

#include "core/hash.h"

namespace silpack {
namespace {

constexpr std::array kContexts = {
    ContextOf<TarState>{"tar",
                        [](const TarState& tar) -> std::optional<std::uint64_t> {
                          if (const auto certain = tar.certainByte()) return hashOf({1, *certain});
                          if (!tar.insideHeader()) return std::nullopt;
                          return hashOf({2, tar.headerPosition(), tar.previousHeaderByte(),
                                         tar.matchesPreviousHeader()});
                        }},
};

}  // namespace

std::span<const ContextOf<TarState>> tarContexts() { return kContexts; }

}  // namespace silpack
