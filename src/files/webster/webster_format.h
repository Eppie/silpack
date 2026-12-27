#pragma once

#include "core/file_format.h"

namespace silpack::webster {

// The Silesia file `webster`: Webster's Unabridged Dictionary of 1913, from Project Gutenberg.
class WebsterFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  void encode(ByteView input, ArithmeticEncoder& encoder) const override;
  Bytes decode(ArithmeticDecoder& decoder, std::size_t size) const override;
  std::unique_ptr<FileModel> makeModel(const History& history) const override;
};

/// The text that WebsterFormat predicts byte by byte: without line breaks, and with short markup.
Bytes condense(ByteView input);

}  // namespace silpack::webster
