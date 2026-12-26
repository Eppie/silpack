#include <algorithm>
#include <array>
#include <cmath>
#include <string>

#include "contexts/context.h"
#include "hash.h"

namespace xmlpack {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;

/// A coarse logarithmic scale, so that similar amounts share statistics.
uint64_t scale(double amount) {
  return amount <= 0 ? 0 : 1 + static_cast<uint64_t>(std::max(0L, std::lround(std::log2(amount + 0.5) * 2)));
}

/// The value so far of one of a baseball player's fields, given something else about the
/// player.
template <auto given>
Hash playerField(const Document& d) {
  if (!d.player().insideField()) return std::nullopt;
  return hashOf({d.xml().openElement(0), given(d.player()), d.xml().valueHash()});
}

constexpr std::array kContexts = {
    // stats1.xml and stats2.xml list the same players with mostly the same statistics.
    Context{"same player, other file",
            [](const Document& d) -> Hash {
              const std::string* earlier = d.xml().samePlayerValue();
              if (!earlier) return std::nullopt;
              return expect(*earlier, trimmed(d.xml().value()), d.xml().terminator());
            }},
    // The pitchers' labels in stats1.xml are off by some columns: HIT_BATTER holds the
    // earned runs and EARNED_RUNS holds all runs. The columns were two digits wide, so
    // the hundreds digit went elsewhere.
    Context{"earned runs",
            [](const Document& d) -> Hash {
              static const uint64_t kEarnedRuns = hashText("HIT_BATTER");
              static const uint64_t kRuns = hashText("EARNED_RUNS");
              const auto earned = d.player().earnedRuns();
              if (!d.player().insideField() || !earned) return std::nullopt;
              const uint64_t field = d.xml().openElement(0);
              if (field == kEarnedRuns) return expect(std::to_string(*earned % 100), d.xml().value(), '<');
              if (field == kRuns) return hashOf({static_cast<uint64_t>(*earned / 2), d.xml().valueHash()});
              return std::nullopt;
            }},
    Context{"statistic, preceding one",
            playerField<[](const PlayerRecord& p) { return scale(p.precedingNumber()); }>},
    Context{"statistic, playing time", playerField<[](const PlayerRecord& p) { return scale(p.playingTime()); }>},
    Context{"statistic, playing time, preceding one",
            playerField<[](const PlayerRecord& p) {
              return hashOf({scale(p.playingTime()) / 2, scale(p.precedingNumber()) / 2});
            }>},
    Context{"statistic, hits, home runs",
            playerField<[](const PlayerRecord& p) {
              return hashOf({scale(p.number("HITS")), scale(p.number("HOME_RUNS")) / 2});
            }>},
    Context{"statistic, position, games",
            playerField<[](const PlayerRecord& p) {
              return hashOf({hashText(p.text("POSITION")), scale(p.number("GAMES")) / 2});
            }>},
    Context{"player number, one before",
            [](const Document& d) -> Hash {
              static const uint64_t kNumber = hashText("NUMBER");
              if (!d.player().insideField() || d.xml().openElement(0) != kNumber) return std::nullopt;
              const std::string_view before = d.player().precedingPlayerNumber();
              const std::string& number = d.xml().value();
              if (!before.starts_with(number)) return hashOf({0, number.size()});
              const auto digit = [&](std::size_t i) {
                return i < before.size() ? static_cast<uint64_t>(before[i]) : uint64_t{0};
              };
              return hashOf({1, digit(number.size()), digit(number.size() + 1) >= '5', number.size()});
            }},

    Context{"TPC data",
            [](const Document& d) -> Hash {
              static const uint64_t kOrder = hashText("O");
              const XmlState& xml = d.xml();
              if (const TpcData::Value* expected = d.tpc().expected()) {
                if (expected->text.empty()) {
                  return hashOf({1, xml.openElement(1), xml.openElement(0), static_cast<uint64_t>(expected->choice),
                                 hashText(d.tpc().textSoFar())});
                }
                const std::string& soFar = d.tpc().textSoFar();
                if (!expected->text.starts_with(soFar)) return std::nullopt;
                const char next = soFar.size() < expected->text.size() ? expected->text[soFar.size()] : '<';
                return hashOf({2, static_cast<std::uint8_t>(next)});
              }
              if (d.tpc().insideOrders() && !xml.insideValue() && xml.openElement(0) == kOrder) {
                return hashOf({3, d.tpc().moreLines(), xml.recentTag(0), xml.sinceBracket()});
              }
              return std::nullopt;
            }},

    Context{"tar",
            [](const Document& d) -> Hash {
              const TarState& tar = d.tar();
              if (const auto certain = tar.certainByte()) return hashOf({1, *certain});
              if (!tar.insideHeader()) return std::nullopt;
              return hashOf({2, tar.headerPosition(), tar.previousHeaderByte(), tar.matchesPreviousHeader()});
            }},
};

}  // namespace

std::span<const Context> dataContexts() { return kContexts; }

}  // namespace xmlpack
