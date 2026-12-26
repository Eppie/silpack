#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "files/xml/xml_state.h"

namespace silpack::xml {

// Remembers the values that fields held, in the order they came.
class ValueHistory {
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

}  // namespace silpack::xml
