#include "files/ooffice/ooffice_format.h"

#include "core/symbols/symbol_coder.h"
#include "files/ooffice/pe_image.h"
#include "files/ooffice/program_coder.h"

namespace silpack::ooffice {

bool OofficeFormat::matches(ByteView input) const {
  return input.size() >= PeImage::kHeaderSize &&
         PeImage::parse(input.first(PeImage::kHeaderSize), input.size()).has_value();
}

void OofficeFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  SymbolEncoder symbols(encoder);
  Bytes image(input.begin(), input.end());
  ProgramCoder(symbols, image).encode();
}

Bytes OofficeFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  SymbolDecoder symbols(decoder);
  Bytes image(size);
  ProgramCoder(symbols, image).decode();
  return image;
}

}  // namespace silpack::ooffice
