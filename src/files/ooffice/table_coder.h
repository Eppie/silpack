#pragma once

#include <cstdint>

#include "core/symbols/field_coder.h"
#include "core/symbols/field_model.h"

namespace silpack::ooffice {

// Codes the tables of switch statements, which stand between the code. The first kind
// lists where the cases are. If there are many values with few cases, a second table of bytes says
// which entry of the first to use for each value.
class TableCoder {
 public:
  explicit TableCoder(FieldCoder& coder);

  /// How many cases there are. The comparison before the switch suggests a number.
  std::uint32_t codeSize(std::uint32_t size, std::uint32_t expected);

  void begin() {
    last_ = beforeLast_ = most_ = 0;
    count_ = 0;
  }
  /// The next case, counted from the start of the function: a number below 2^24.
  std::uint32_t codeCase(std::uint32_t offset, std::uint32_t function);
  /// The next byte of a table of the second kind.
  std::uint8_t codeIndex(std::uint8_t index);

 private:
  FieldCoder& coder_;
  FieldModel size_;
  FieldModel case_;
  FieldModel index_;

  std::uint32_t last_ = 0;
  std::uint32_t beforeLast_ = 0;
  std::uint32_t most_ = 0;
  std::uint32_t count_ = 0;
};

}  // namespace silpack::ooffice
