#include "files/all_formats.h"

#include <stdexcept>

#include "core/fail.h"
#include "core/symbols/symbol_coder.h"
#include "files/ooffice/pe_image.h"
#include "files/ooffice/program_coder.h"

namespace silpack::ooffice {
namespace {

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  const auto layout = PeImage::parse(input, input.size());
  if (!layout) return false;
  SymbolEncoder symbols(encoder);
  Bytes image(input.begin(), input.end());
  ProgramCoder(symbols, image).encode(*layout);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  if (!PeImage::validFileSize(size)) fail("invalid PE file size");
  SymbolDecoder symbols(decoder);
  Bytes image(size);
  ProgramCoder(symbols, image).decode();
  return image;
}

}  // namespace

// The file "ooffice": a library of OpenOffice.org for Windows, compiled for 32-bit x86.
// Nearly all of it is machine code, which is coded as a series of instructions. The numbers and
// texts around the code are coded byte by byte.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::ooffice
