#pragma once

#include "core/file_format.h"

namespace silpack::nci {

// The Silesia file `nci`: 8,964 molecules from the database of the National Cancer
// Institute. Codes each one as a molecule. Text that is not a molecule is coded as text.
class NciFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::nci
