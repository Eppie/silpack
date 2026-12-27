#pragma once

#include "core/file_format.h"

namespace silpack::dickens {

// The Silesia file `dickens`: novels by Charles Dickens, as plain text from Project Gutenberg,
// with lines wrapped to a width and ended by CR LF. Any text with CR LF line ends works.
class DickensFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
};

}  // namespace silpack::dickens
