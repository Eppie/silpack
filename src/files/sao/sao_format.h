#pragma once

#include "core/file_format.h"

namespace silpack::sao {

// The Silesia file `sao`: 258,997 stars from the catalog of the Smithsonian Astrophysical
// Observatory. A header of 28 bytes is followed by 28 bytes per star.
class SaoFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::sao
