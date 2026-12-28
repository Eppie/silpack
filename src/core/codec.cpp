#include "core/codec.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "core/coding/byte_stream.h"
#include "core/progress.h"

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
    if ((shift == 63 && byte > 1) || (shift != 0 && byte == 0))
      throw std::runtime_error("invalid archive size header");
    value |= std::uint64_t{byte & 0x7Fu} << shift;
    if (byte < 0x80) return value;
  }
  throw std::runtime_error("not a compressed file");
}

}  // namespace

Bytes compress(ByteView input, FormatList formats) {
  if (formats.size() >= (1u << kFormatBits)) throw std::invalid_argument("too many file formats");
  if (input.size() > (std::numeric_limits<std::uint64_t>::max() >> kFormatBits))
    throw std::length_error("file size does not fit the archive header");
  progress::begin(input.size());
  // Reserve the format bits in the first byte. The ID is known only after
  // a format accepts the input. Filling it in never changes the header length.
  Bytes output;
  writeInteger(std::uint64_t{input.size()} << kFormatBits, output);
  ArithmeticEncoder encoder(output);
  for (std::size_t i = 0; i < formats.size(); ++i) {
    if (!formats[i].tryEncode(input, encoder)) continue;
    output.front() |= static_cast<std::uint8_t>(i + 1);
    encoder.finish();
    return output;
  }
  encodeBytes(input, encoder);
  encoder.finish();
  return output;
}

Bytes decompress(ByteView input, FormatList formats, std::size_t limit) {
  const std::uint64_t header = readInteger(input);
  const std::size_t number = header % (1 << kFormatBits);
  if (number > formats.size()) throw std::runtime_error("unknown file format");

  if ((header >> kFormatBits) > limit) throw std::runtime_error("declared output size exceeds limit");
  const auto size = static_cast<std::size_t>(header >> kFormatBits);
  progress::begin(size);
  ArithmeticDecoder decoder(input, limit);
  auto result = number == 0 ? decodeBytes(decoder, size) : formats[number - 1].decode(decoder, size);
  decoder.finish();
  if (result.size() != size) throw std::runtime_error("decoded size differs from archive header");
  return result;
}

}  // namespace silpack
