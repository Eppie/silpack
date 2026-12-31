#include "core/coding/byte_stream.h"

#include <algorithm>

#include "core/model/context_mixing_predictor.h"
#include "core/progress.h"

namespace silpack {

void encodeBytes(ByteView bytes, ArithmeticEncoder& encoder, const ModelFactory& create, ByteView example) {
  progress::Stream progress(bytes.size());
  ContextMixingPredictor predictor(create, example);
  for (const std::uint8_t byte : bytes) {
    for (int shift = 7; shift >= 0; --shift) {
      const int bit = (byte >> shift) & 1;
      encoder.encode(bit, predictor.p1());
      predictor.update(bit);
    }
    progress.advance();
  }
}

Bytes decodeBytes(ArithmeticDecoder& decoder, std::size_t size, const ModelFactory& create,
                  ByteView example) {
  decoder.checkedSize(size);
  progress::Stream progress(size);
  ContextMixingPredictor predictor(create, example);
  Bytes data(size);
  constexpr std::size_t kBlock = 1024;
  for (std::size_t at = 0; at < size; at += kBlock) {
    const auto block = std::span(data).subspan(at, std::min(kBlock, size - at));
    decodeInto(decoder, predictor, block);
    progress.advance(block.size());
  }
  return data;
}

void decodeInto(ArithmeticDecoder& decoder, ContextMixingPredictor& predictor,
                std::span<std::uint8_t> output) {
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
