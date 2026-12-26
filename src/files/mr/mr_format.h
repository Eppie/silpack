#pragma once

#include "core/file_format.h"

namespace silpack::mr {

// The Silesia file `mr`: magnetic resonance images of a head, in the DICOM format. A header
// describes the scan. The 19 slices follow, with 512 x 512 pixels of 16 bits each.
class MrFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::mr
