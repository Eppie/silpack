#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "core/input/history.h"
#include "core/input/tar_state.h"
#include "core/input/word_state.h"
#include "files/xml/tpc_data.h"
#include "files/xml/xml_state.h"

namespace silpack::xml {

// Remembers the values that fields held, in the order they came.
class XmlValueHistory {
 public:
  /// `xml` must not have taken in `byte` yet.
  void next(const XmlState& xml, std::uint8_t byte);

  /// Hash of the latest value of the field, or 0.
  std::uint64_t latest(std::uint64_t field) const { return find(field).latest; }
  /// Hash of the value before that one, or 0.
  std::uint64_t secondLatest(std::uint64_t field) const { return find(field).secondLatest; }

  const std::string& lastAttribute() const { return lastAttribute_; }
  /// Hash of who is speaking, in the plays.
  std::uint64_t speaker() const { return speaker_; }

 private:
  struct Latest {
    std::uint64_t latest = 0;
    std::uint64_t secondLatest = 0;
  };
  Latest find(std::uint64_t field) const {
    const auto found = values_.find(field);
    return found == values_.end() ? Latest{} : found->second;
  }

  std::unordered_map<std::uint64_t, Latest> values_;
  std::string lastAttribute_;
  std::uint64_t speaker_ = 0;
};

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

// Keeps track of which piece of TpcData comes next while reading tpc.xml.
class TpcState {
 public:
  /// `xml` must already have taken in `byte`.
  void next(const XmlState& xml, std::uint8_t byte);

  /// What the current field should hold, or null if unknown or not in a field.
  const TpcData::Value* expected() const { return expected_; }
  /// What has been read of the current field.
  const std::string& textSoFar() const { return textSoFar_; }

  /// Whether we are among the orders, so that moreLines() means something.
  bool insideOrders() const { return order_ > 0 && order_ <= data_.lineCounts().size(); }
  /// Whether the current order has more line items to come.
  bool moreLines() const { return linesSeen_ < data_.lineCounts()[order_ - 1]; }

 private:
  TpcData data_;
  std::unordered_map<std::uint64_t, std::size_t> timesSeen_;  // by TpcData::key()
  const TpcData::Value* expected_ = nullptr;
  std::string textSoFar_;
  std::size_t order_ = 0;  // counting from 1
  int linesSeen_ = 0;
};

// Everything known about the tar of XML files up to the current position.
class XmlDocument {
 public:
  explicit XmlDocument(const History& history) : history_(history) {}

  void next(std::uint8_t byte);

  enum class Part { kText, kTag, kAttribute, kTarStructure };
  Part part() const;

  const History& history() const { return history_; }
  const TarState& tar() const { return tar_; }
  const XmlState& xml() const { return xml_; }
  const WordState& words() const { return words_; }
  const XmlValueHistory& values() const { return values_; }
  const PlayerRecord& player() const { return player_; }
  const TpcState& tpc() const { return tpc_; }

 private:
  const History& history_;
  TarState tar_;
  XmlState xml_;
  WordState words_;
  XmlValueHistory values_;
  PlayerRecord player_;
  TpcState tpc_;
};

}  // namespace silpack::xml
