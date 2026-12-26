#include "core/file_format.h"

#include "core/model/blended_predictor.h"

namespace silpack {

void FileFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  encodeBytes(prepare(input), encoder);
}

Bytes FileFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  return restore(decodeBytes(decoder, size));
}

void FileFormat::encodeBytes(ByteView bytes, ArithmeticEncoder& encoder) const {
  BlendedPredictor predictor(*this);
  for (const std::uint8_t byte : bytes) {
    for (int shift = 7; shift >= 0; --shift) {
      const int bit = (byte >> shift) & 1;
      encoder.encode(bit, predictor.p1());
      predictor.update(bit);
    }
  }
}

Bytes FileFormat::decodeBytes(ArithmeticDecoder& decoder, std::size_t size) const {
  BlendedPredictor predictor(*this);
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

}  // namespace silpack
