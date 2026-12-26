#pragma once

#include "core/file_format.h"

namespace silpack::mozilla {

// The Silesia file `mozilla`: a tar of the web browser Mozilla 1.0 for Tru64 UNIX.
class MozillaFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::mozilla
