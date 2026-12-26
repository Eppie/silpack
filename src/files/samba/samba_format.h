#pragma once

#include "core/file_format.h"

namespace silpack::samba {

// The Silesia file `samba`: a tar with the source code of Samba 2.2.3a and its manuals.
class SambaFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::samba
