#pragma once

#include "core/file_format.h"

namespace silpack::reymont {

// The Silesia file `reymont`: "Chłopi", a novel by Władysław Reymont, as an uncompressed PDF file
// made by pdfTeX.
class ReymontFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::reymont
