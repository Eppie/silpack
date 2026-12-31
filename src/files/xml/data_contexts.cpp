#include <algorithm>
#include <array>
#include <string>

#include "core/hash.h"
#include "core/model/stretch_squash.h"
#include "files/xml/contexts.h"

namespace silpack::xml {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;

/// A coarse logarithmic scale, so that similar amounts share statistics.
uint64_t scale(double amount) {
  constexpr float kStepsPerE = 2 * 1.44269504f;  // two steps for each doubling
  return amount <= 0
             ? 0
             : 1 + static_cast<uint64_t>(
                       std::max(0.0f, naturalLog(static_cast<float>(amount) + 0.5f) * kStepsPerE) + 0.5f);
}

/// The value so far of one of a baseball player's fields, given something else about the
/// player.
template <auto given>
Hash playerField(const XmlDocument& d) {
  if (!d.player().insideField()) return std::nullopt;
  return hashOf({d.xml().openElement(0), given(d.player()), d.xml().valueHash()});
}

constexpr std::array kContexts = {
    // stats1.xml and stats2.xml list the same players with mostly the same statistics.
    XmlContext{"same player, other file",
               [](const XmlDocument& d) -> Hash {
                 const std::string* earlier = d.xml().samePlayerValue();
                 if (!earlier) return std::nullopt;
                 return expect(*earlier, trimmed(d.xml().value()), d.xml().terminator());
               }},
    // The pitchers' labels in stats1.xml are off by some columns: HIT_BATTER holds the
    // earned runs and EARNED_RUNS holds all runs. The columns were two digits wide, so
    // the hundreds digit went elsewhere.
    XmlContext{"earned runs",
               [](const XmlDocument& d) -> Hash {
                 static const uint64_t kEarnedRuns = hashText("HIT_BATTER");
                 static const uint64_t kRuns = hashText("EARNED_RUNS");
                 const auto earned = d.player().earnedRuns();
                 if (!d.player().insideField() || !earned) return std::nullopt;
                 const uint64_t field = d.xml().openElement(0);
                 if (field == kEarnedRuns) return expect(std::to_string(*earned % 100), d.xml().value(), '<');
                 if (field == kRuns) return hashOf({static_cast<uint64_t>(*earned / 2), d.xml().valueHash()});
                 return std::nullopt;
               }},
    XmlContext{"statistic, preceding one",
               playerField<[](const PlayerRecord& p) { return scale(p.precedingNumber()); }>},
    XmlContext{"statistic, playing time",
               playerField<[](const PlayerRecord& p) { return scale(p.playingTime()); }>},
    XmlContext{"statistic, playing time, preceding one", playerField<[](const PlayerRecord& p) {
                 return hashOf({scale(p.playingTime()) / 2, scale(p.precedingNumber()) / 2});
               }>},
    XmlContext{"statistic, hits, home runs", playerField<[](const PlayerRecord& p) {
                 return hashOf({scale(p.number("HITS")), scale(p.number("HOME_RUNS")) / 2});
               }>},
    XmlContext{"statistic, position, games", playerField<[](const PlayerRecord& p) {
                 return hashOf({hashText(p.text("POSITION")), scale(p.number("GAMES")) / 2});
               }>},
    XmlContext{"player number, one before",
               [](const XmlDocument& d) -> Hash {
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

    XmlContext{"TPC data",
               [](const XmlDocument& d) -> Hash {
                 static const uint64_t kOrder = hashText("O");
                 const XmlState& xml = d.xml();
                 if (const TpcData::Value* expected = d.tpc().expected()) {
                   if (expected->text.empty()) {
                     return hashOf({1, xml.openElement(1), xml.openElement(0),
                                    static_cast<uint64_t>(expected->choice), hashText(d.tpc().textSoFar())});
                   }
                   const std::string& soFar = d.tpc().textSoFar();
                   if (!expected->text.starts_with(soFar)) return std::nullopt;
                   const char next =
                       soFar.size() < expected->text.size() ? expected->text[soFar.size()] : '<';
                   return hashOf({2, static_cast<std::uint8_t>(next)});
                 }
                 if (d.tpc().insideOrders() && !xml.insideValue() && xml.openElement(0) == kOrder) {
                   return hashOf({3, d.tpc().moreLines(), xml.recentTag(0), xml.sinceBracket()});
                 }
                 return std::nullopt;
               }},
};

}  // namespace

std::span<const XmlContext> dataContexts() { return kContexts; }

}  // namespace silpack::xml
