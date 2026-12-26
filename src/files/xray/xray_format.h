#pragma once

#include "core/file_format.h"

namespace silpack::xray {

// The Silesia file `x-ray`: an X-ray of a hand, digitized with a film scanner. A header of 240
// bytes is followed by the pixels, row by row: 12 bits each, stored in two bytes.
class XrayFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::xray
