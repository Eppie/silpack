#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <type_traits>

#include "core/coding/byte_stream.h"
#include "core/model/context_mixing_predictor.h"
#include "core/progress.h"
#include "core/text/section.h"
#include "core/text/token_correction.h"

namespace silpack::text {

// The main text stream keeps the usual predictor intact. Train the extra
// correction separately on its final probabilities in both directions.
template <typename Coder>
void codeTokens(Bytes& bytes, const ModelFactory& model, std::span<const Section> sections,
                Coder& coder) {
  constexpr bool kReading = std::is_same_v<Coder, ArithmeticDecoder>;
  if constexpr (kReading) coder.checkedSize(bytes.size());
  progress::Stream progress(bytes.size());
  ContextMixingPredictor predictor(model);
  TokenCorrection correction;
  std::size_t at = 0;
  for (const auto& section : sections) {
    if (section.end < at || section.end > bytes.size()) throw std::runtime_error("bad text section");
    correction.beginFile(at);
    while (at < section.end) {
      correction.beginByte(ByteView(bytes).first(at));
      int value = 0;
      for (int shift = 7; shift >= 0; --shift) {
        const auto probability = correction.predict(predictor.p1());
        int bit;
        if constexpr (kReading) {
          bit = coder.decode(probability);
          value = (value << 1) | bit;
        } else {
          bit = (bytes[at] >> shift) & 1;
          coder.encode(bit, probability);
        }
        predictor.update(bit);
        correction.learn(bit);
      }
      if constexpr (kReading) bytes[at] = static_cast<std::uint8_t>(value);
      correction.endByte(ByteView(bytes).first(++at));
      progress.advance();
    }
  }
  if (at != bytes.size()) throw std::runtime_error("incomplete text sections");
}

}  // namespace silpack::text
