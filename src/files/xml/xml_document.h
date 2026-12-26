#pragma once

#include <cstdint>

#include "core/input/history.h"
#include "core/input/tar_state.h"
#include "core/input/word_state.h"
#include "files/xml/player_record.h"
#include "files/xml/tpc_state.h"
#include "files/xml/value_history.h"
#include "files/xml/xml_state.h"

namespace silpack::xml {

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
  const ValueHistory& values() const { return values_; }
  const PlayerRecord& player() const { return player_; }
  const TpcState& tpc() const { return tpc_; }

 private:
  const History& history_;
  TarState tar_;
  XmlState xml_;
  WordState words_;
  ValueHistory values_;
  PlayerRecord player_;
  TpcState tpc_;
};

}  // namespace silpack::xml
