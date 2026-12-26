#include "codec.h"

#include <cstddef>
#include <optional>

#include "arithmetic_coder.h"
#include "predictor.h"
#include "transforms.h"

// Compressed layout: a 4-byte little-endian integer, then the arithmetic-coded payload.
// The integer is the original size, plus kReordered if the tar members were reordered.
namespace xmlpack {
namespace {

constexpr std::size_t kHeaderBytes = 4;
constexpr std::size_t kReordered = std::size_t{1} << 31;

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
  data.reserve(size);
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
  const std::optional<Bytes> reordered = reorderMembers(input);
  const std::size_t header = input.size() | (reordered ? kReordered : 0);

  Bytes output;
  for (std::size_t i = 0; i < kHeaderBytes; ++i) {
    output.push_back(static_cast<std::uint8_t>(header >> (8 * i)));
  }
  encodePayload(reordered ? ByteView(*reordered) : input, output);
  return output;
}

Bytes decompress(ByteView input) {
  std::size_t header = 0;
  for (std::size_t i = 0; i < kHeaderBytes; ++i) header |= std::size_t{input[i]} << (8 * i);

  Bytes data = decodePayload(input.subspan(kHeaderBytes), header & ~kReordered);
  return header & kReordered ? restoreMemberOrder(data) : data;
}

}  // namespace xmlpack
