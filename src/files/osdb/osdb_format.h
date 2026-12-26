#pragma once

#include "core/file_format.h"

namespace silpack::osdb {

// The Silesia file `osdb`: a table of a database benchmark, in the format of MySQL. It can be made
// again from scratch, so only the recipe is coded. See test_table.h.
class OsdbFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::osdb
