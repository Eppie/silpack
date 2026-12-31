#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/bytes.h"
#include "core/coding/arithmetic_coder.h"
#include "core/file_model.h"

namespace silpack {

class ContextMixingPredictor;

// Code a byte stream using the shared predictor and optional format-specific
// model. Both sides learn the same example before the first byte.
void encodeBytes(ByteView bytes, ArithmeticEncoder& encoder,
                 const ModelFactory& create = makeModel<FileModel>, ByteView example = {});
Bytes decodeBytes(ArithmeticDecoder& decoder, std::size_t size,
                  const ModelFactory& create = makeModel<FileModel>, ByteView example = {});

/// Continue decoding a stream in chunks, preserving the predictor between calls.
void decodeInto(ArithmeticDecoder& decoder, ContextMixingPredictor& predictor,
                std::span<std::uint8_t> output);

}  // namespace silpack
