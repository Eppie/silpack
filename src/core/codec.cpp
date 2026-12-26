#include "core/codec.h"

#include <cstddef>
#include <cstdint>
#include <stdexcept>

#include "core/coding/arithmetic_coder.h"
#include "core/model/blended_predictor.h"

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

// Entropy-codes `data` onto the end of `output`.
void encodePayload(ByteView data, const FileFormat& format, Bytes& output) {
  BlendedPredictor predictor(format);
  ArithmeticEncoder encoder(output);
  for (const std::uint8_t byte : data) {
    for (int shift = 7; shift >= 0; --shift) {
      const int bit = (byte >> shift) & 1;
      encoder.encode(bit, predictor.p1());
      predictor.update(bit);
    }
  }
  encoder.finish();
}

// Inverse of encodePayload(); `size` is the number of bytes to restore.
Bytes decodePayload(ByteView payload, const FileFormat& format, std::size_t size) {
  BlendedPredictor predictor(format);
  ArithmeticDecoder decoder(payload);
  Bytes data;
  data.reserve(size);
  while (data.size() < size) {
    int byte = 0;
    for (int i = 0; i < 8; ++i) {
      const int bit = decoder.decode(predictor.p1());
      predictor.update(bit);
      byte = (byte << 1) | bit;
    }
    data.push_back(static_cast<std::uint8_t>(byte));
  }
  return data;
}

}  // namespace

Bytes compress(ByteView input, FormatList formats) {
  const std::size_t number = findFormat(input, formats);
  const FileFormat& format = formatNumber(number, formats);

  Bytes output;
  writeInteger(std::uint64_t{input.size()} << kFormatBits | number, output);
  encodePayload(format.prepare(input), format, output);
  return output;
}

Bytes decompress(ByteView input, FormatList formats) {
  const std::uint64_t header = readInteger(input);
  const std::size_t number = header % (1 << kFormatBits);
  if (number > formats.size()) throw std::runtime_error("unknown file format");

  const FileFormat& format = formatNumber(number, formats);
  return format.restore(decodePayload(input, format, header >> kFormatBits));
}

}  // namespace silpack
