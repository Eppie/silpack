#include "files/all_formats.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>

#include "core/little_endian.h"
#include "core/progress.h"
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

int readPixel(ByteView input, std::size_t offset) { return static_cast<int>(readLe16(input, offset)); }

void codeHeader(SymbolCoder& coder, std::span<std::uint8_t> header) {
  SymbolModel model({.bits = 8, .contexts = 2});
  std::uint8_t last = 0;
  for (std::uint8_t& byte : header) {
    byte = static_cast<std::uint8_t>(coder.code(model, byte, {last, 0}));
    last = byte;
  }
}

bool validSize(std::size_t size) {
  return size > kHeaderSize && (size - kHeaderSize) % kPixelSize == 0;
}

std::optional<std::size_t> imageWidth(ByteView header, std::size_t size) {
  for (std::size_t i = 0; i < kSignature.size(); ++i) {
    if (header[i] != kSignature[i]) return std::nullopt;
  }
  const std::size_t bytes = size - kHeaderSize;
  const std::size_t width = readField(header, kWidthField), height = readField(header, kHeightField);
  if (width * height != bytes / kPixelSize) return std::nullopt;
  return width;
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  if (!validSize(input.size())) return false;
  const auto width = imageWidth(input, input.size());
  if (!width) return false;
  for (std::size_t i = kHeaderSize; i < input.size(); i += kPixelSize) {
    if (readPixel(input, i) >> PixelCoder::kPixelBits != 0) return false;
  }
  SymbolEncoder symbols(encoder);
  Bytes header(input.begin(), input.begin() + kHeaderSize);
  codeHeader(symbols, header);
  ImageCoder image(symbols, *width);
  progress::Stream progress(input.size() - kHeaderSize);
  for (std::size_t i = kHeaderSize; i < input.size(); i += kPixelSize) {
    image.code(readPixel(input, i));
    progress.advance(kPixelSize);
  }
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  if (!validSize(size)) throw std::runtime_error("invalid X-ray image size");
  SymbolDecoder symbols(decoder);
  Bytes output(kHeaderSize);
  codeHeader(symbols, output);
  const auto width = imageWidth(output, size);
  if (!width) throw std::runtime_error("invalid X-ray header or image size");
  output.reserve(size);
  ImageCoder image(symbols, *width);
  progress::Stream progress(size - kHeaderSize);
  while (output.size() < size) {
    const int pixel = image.code(0);
    progress.advance(kPixelSize);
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
