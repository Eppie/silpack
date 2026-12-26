#include "core/codec.h"

#include <cstddef>
#include <cstdint>
#include <stdexcept>

#include "core/coding/arithmetic_coder.h"

// Compressed layout: one integer, then the arithmetic-coded payload. The lower 4 bits of the
// integer say which format the file has: 0 for none in particular, otherwise 1 + the
// position in the FormatList. The rest is the original size. It is stored 7 bits at a time,
// lowest first; the top bit of each byte says whether another one follows.
namespace silpack {
namespace {

constexpr int kFormatBits = 4;

void writeInteger(std::uint64_t value, Bytes& output) {
  for (; value >= 0x80; value >>= 7) output.push_back(static_cast<std::uint8_t>(value | 0x80));
  output.push_back(static_cast<std::uint8_t>(value));
}

/// Removes the integer from the front of `input`.
std::uint64_t readInteger(ByteView& input) {
  std::uint64_t value = 0;
  for (int shift = 0; shift < 64 && !input.empty(); shift += 7) {
    const std::uint8_t byte = input.front();
    input = input.subspan(1);
    value |= std::uint64_t{byte & 0x7Fu} << shift;
    if (byte < 0x80) return value;
  }
  throw std::runtime_error("not a compressed file");
}

const FileFormat& formatNumber(std::size_t number, FormatList formats) {
  static const FileFormat kUnknownFile;
  return number == 0 ? kUnknownFile : *formats[number - 1];
}

std::size_t findFormat(ByteView input, FormatList formats) {
  for (std::size_t i = 0; i < formats.size(); ++i) {
    if (formats[i]->matches(input)) return i + 1;
  }
  return 0;
}

}  // namespace

Bytes compress(ByteView input, FormatList formats) {
  const std::size_t number = findFormat(input, formats);
  const FileFormat& format = formatNumber(number, formats);

  Bytes output;
  writeInteger(std::uint64_t{input.size()} << kFormatBits | number, output);
  ArithmeticEncoder encoder(output);
  format.encode(input, encoder);
  encoder.finish();
  return output;
}

Bytes decompress(ByteView input, FormatList formats) {
  const std::uint64_t header = readInteger(input);
  const std::size_t number = header % (1 << kFormatBits);
  if (number > formats.size()) throw std::runtime_error("unknown file format");

  ArithmeticDecoder decoder(input);
  return formatNumber(number, formats).decode(decoder, header >> kFormatBits);
}

}  // namespace silpack
