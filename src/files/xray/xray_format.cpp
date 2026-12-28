#include "files/all_formats.h"

#include <array>
#include <cstdint>
#include <span>

#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/xray/image_coder.h"

namespace silpack::xray {
namespace {

constexpr std::size_t kHeaderSize = 240;
constexpr std::size_t kPixelSize = 2;
constexpr std::array<std::uint8_t, 4> kSignature = {0xD0, 0x01, 0x00, 0x10};

// Where the header has the size of the image. Its numbers have the high byte first, unlike the
// pixels.
constexpr std::size_t kWidthField = 4;
constexpr std::size_t kHeightField = 6;

std::size_t readField(ByteView header, std::size_t offset) {
  return header[offset] * 256u + header[offset + 1];
}

int readPixel(ByteView input, std::size_t offset) { return input[offset] | input[offset + 1] << 8; }

void codeHeader(SymbolCoder& coder, std::span<std::uint8_t> header) {
  SymbolModel model({.bits = 8, .contexts = 2});
  std::uint8_t last = 0;
  for (std::uint8_t& byte : header) {
    byte = static_cast<std::uint8_t>(coder.code(model, byte, {last, 0}));
    last = byte;
  }
}

bool matches(ByteView input) {
  if (input.size() <= kHeaderSize) return false;
  for (std::size_t i = 0; i < kSignature.size(); ++i) {
    if (input[i] != kSignature[i]) return false;
  }
  const std::size_t pixels = readField(input, kWidthField) * readField(input, kHeightField);
  if (input.size() != kHeaderSize + pixels * kPixelSize) return false;
  for (std::size_t i = kHeaderSize; i < input.size(); i += kPixelSize) {
    if (readPixel(input, i) >> PixelCoder::kPixelBits != 0) return false;
  }
  return true;
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  if (!matches(input)) return false;
  SymbolEncoder symbols(encoder);
  Bytes header(input.begin(), input.begin() + kHeaderSize);
  codeHeader(symbols, header);
  ImageCoder image(symbols, readField(header, kWidthField));
  for (std::size_t i = kHeaderSize; i < input.size(); i += kPixelSize) image.code(readPixel(input, i));
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder symbols(decoder);
  Bytes output(kHeaderSize);
  output.reserve(size);
  codeHeader(symbols, output);
  ImageCoder image(symbols, readField(output, kWidthField));
  while (output.size() < size) {
    const int pixel = image.code(0);
    output.push_back(static_cast<std::uint8_t>(pixel));
    output.push_back(static_cast<std::uint8_t>(pixel >> 8));
  }
  return output;
}

}  // namespace

// The Silesia file `x-ray`: an X-ray of a hand, digitized with a film scanner. A header of 240
// bytes is followed by the pixels, row by row: 12 bits each, stored in two bytes.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::xray
