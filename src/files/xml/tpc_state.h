#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

#include "files/xml/tpc_data.h"
#include "files/xml/xml_state.h"

namespace silpack::xml {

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

}  // namespace silpack::xml
