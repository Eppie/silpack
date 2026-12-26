#include "codec.h"

#include <cstddef>

#include "arithmetic_coder.h"
#include "predictor.h"

// Compressed layout: the original size as a 4-byte little-endian integer, then the
// arithmetic-coded payload.
namespace xmlpack {
namespace {

constexpr std::size_t kSizeBytes = 4;

// Entropy-codes `data` onto the end of `output`.
void encodePayload(ByteView data, Bytes& output) {
  const auto predictor = makePredictor();
  ArithmeticEncoder encoder(output);
  for (const std::uint8_t byte : data) {
    for (int shift = 7; shift >= 0; --shift) {
      const int bit = (byte >> shift) & 1;
      encoder.encode(bit, predictor->p1());
      predictor->update(bit);
    }
  }
  encoder.finish();
}

// Inverse of encodePayload(); `size` is the number of bytes to restore.
Bytes decodePayload(ByteView payload, std::size_t size) {
  const auto predictor = makePredictor();
  ArithmeticDecoder decoder(payload);
  Bytes data;
  while (data.size() < size) {
    int byte = 0;
    for (int i = 0; i < 8; ++i) {
      const int bit = decoder.decode(predictor->p1());
      predictor->update(bit);
      byte = (byte << 1) | bit;
    }
    data.push_back(static_cast<std::uint8_t>(byte));
  }
  return data;
}

}  // namespace

Bytes compress(ByteView input) {
  Bytes output;
  for (std::size_t i = 0; i < kSizeBytes; ++i) {
    output.push_back(static_cast<std::uint8_t>(input.size() >> (8 * i)));
  }
  encodePayload(input, output);
  return output;
}

Bytes decompress(ByteView input) {
  std::size_t size = 0;
  for (std::size_t i = 0; i < kSizeBytes; ++i) size |= std::size_t{input[i]} << (8 * i);
  return decodePayload(input.subspan(kSizeBytes), size);
}

}  // namespace xmlpack
