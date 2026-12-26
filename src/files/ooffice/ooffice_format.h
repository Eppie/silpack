#pragma once

#include <cstddef>

#include "core/file_format.h"

namespace silpack::ooffice {

// The file "ooffice": a library of OpenOffice.org for Windows, compiled for 32-bit x86.
// Nearly all of it is machine code, which is coded as a series of instructions. The numbers and
// texts around the code are coded byte by byte.
class OofficeFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::ooffice
