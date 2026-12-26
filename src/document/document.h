#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "bytes.h"
#include "document/followers.h"
#include "document/player_record.h"
#include "document/tar_state.h"
#include "document/tpc_state.h"
#include "document/value_history.h"
#include "document/word_state.h"
#include "document/xml_state.h"

namespace xmlpack {

// Everything known about the input up to the current position.
class Document {
 public:
  void next(std::uint8_t byte);

  enum class Part { kText, kTag, kAttribute, kTarStructure };
  Part part() const;

  const Bytes& bytes() const { return bytes_; }
  /// The last eight bytes; the latest is lowest.
  std::uint64_t lastBytes() const { return lastBytes_; }
  /// Hash of the last `count` bytes.
  std::uint64_t hashOfLast(std::size_t count) const { return hashOfEnd(bytes_, count); }
  static std::uint64_t hashOfEnd(const Bytes& bytes, std::size_t count);

  /// Bytes since the last line break, and the length of the line before.
  std::size_t column() const { return column_; }
  std::size_t previousColumn() const { return previousColumn_; }

  /// Hash of the current run of letters, digits and underscores, anywhere: 0 is the one
  /// being read (or 0 between runs), 1 and 2 are the finished ones before it.
  std::uint64_t token(std::size_t age) const { return tokens_[age]; }

  const TarState& tar() const { return tar_; }
  const XmlState& xml() const { return xml_; }
  const WordState& words() const { return words_; }
  const ValueHistory& values() const { return values_; }
  const Followers& followers() const { return followers_; }
  const PlayerRecord& player() const { return player_; }
  const TpcState& tpc() const { return tpc_; }

 private:
  void updateTokens(std::uint8_t byte);

  Bytes bytes_;
  std::uint64_t lastBytes_ = 0;
  std::size_t column_ = 0;
  std::size_t previousColumn_ = 0;
  std::array<std::uint64_t, 3> tokens_{};

  TarState tar_;
  XmlState xml_;
  WordState words_;
  ValueHistory values_;
  Followers followers_;
  PlayerRecord player_;
  TpcState tpc_;
};

}  // namespace xmlpack
