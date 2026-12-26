#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "files/xml/xml_state.h"

namespace silpack::xml {

// The statistics read so far for the current baseball player, in stats1.xml and
// stats2.xml.
class PlayerRecord {
 public:
  /// `xml` must already have taken in `byte`.
  void next(const XmlState& xml, std::uint8_t byte);

  /// Whether the current position is the value of one of the player's fields.
  bool insideField() const { return insideField_; }

  /// A field's number, or -1 if it has not come up yet. Fractions are kept for the ERA,
  /// and INNINGS counts thirds of an inning.
  double number(std::string_view field) const;
  /// A field's text, or nothing if it has not come up yet.
  std::string_view text(std::string_view field) const;
  /// The number in the field before this one.
  double precedingNumber() const { return precedingNumber_; }
  /// How much the player played: at-bats, or else innings, or else games.
  double playingTime() const;
  /// The NUMBER of the player before this one. Numbers go up within a team.
  std::string_view precedingPlayerNumber() const { return precedingPlayerNumber_; }

  /// Earned runs, worked out from the ERA and the innings.
  std::optional<int> earnedRuns() const;

 private:
  void finishField(std::string_view text);

  bool insideField_ = false;
  std::uint64_t field_ = 0;
  std::string value_;
  std::unordered_map<std::uint64_t, double> numbers_;
  std::unordered_map<std::uint64_t, std::string> texts_;
  double precedingNumber_ = 0;
  std::string precedingPlayerNumber_;
};

}  // namespace silpack::xml
