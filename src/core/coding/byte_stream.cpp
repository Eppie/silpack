#include "core/coding/byte_stream.h"

#include "core/model/blended_predictor.h"

namespace silpack {

void encodeBytes(ByteView bytes, ArithmeticEncoder& encoder, const ModelFactory& create, ByteView example) {
  BlendedPredictor predictor(create, example);
  for (const std::uint8_t byte : bytes) {
    for (int shift = 7; shift >= 0; --shift) {
      const int bit = (byte >> shift) & 1;
      encoder.encode(bit, predictor.p1());
      predictor.update(bit);
    }
  }
}

Bytes decodeBytes(ArithmeticDecoder& decoder, std::size_t size, const ModelFactory& create,
                  ByteView example) {
  decoder.checkedSize(size);
  BlendedPredictor predictor(create, example);
  Bytes data(size);
  decodeInto(decoder, predictor, data);
  return data;
}

void decodeInto(ArithmeticDecoder& decoder, BlendedPredictor& predictor, std::span<std::uint8_t> output) {
  for (auto& out : output) {
    int byte = 0;
    for (int i = 0; i < 8; ++i) {
      const int bit = decoder.decode(predictor.p1());
      predictor.update(bit);
      byte = (byte << 1) | bit;
    }
    out = static_cast<std::uint8_t>(byte);
  }
}

}  // namespace silpack
