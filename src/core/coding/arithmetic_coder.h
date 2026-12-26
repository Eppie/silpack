#pragma once

#include <cstddef>
#include <cstdint>

#include "core/bytes.h"
#include "core/coding/predictor.h"

namespace silpack {

// Binary arithmetic coder over the 64-bit interval [low, high]. Each bit narrows
// the interval in proportion to its probability; leading bytes on which both ends
// agree are final and get shifted out. Input past the end reads as zeros.

class ArithmeticEncoder {
 public:
  explicit ArithmeticEncoder(Bytes& output) : output_(output) {}

  /// Encodes `bit`, given the probability that it is 1.
  void encode(int bit, Probability p1);

  /// Writes the last byte. Call once, after the last bit.
  void finish();

 private:
  Bytes& output_;
  std::uint64_t low_ = 0;
  std::uint64_t high_ = ~std::uint64_t{0};
};

class ArithmeticDecoder {
 public:
  explicit ArithmeticDecoder(ByteView input);

  /// Decodes one bit. `p1` must equal the value the encoder used for this bit.
  int decode(Probability p1);

 private:
  std::uint8_t nextByte();

  ByteView input_;
  std::size_t position_ = 0;
  std::uint64_t low_ = 0;
  std::uint64_t high_ = ~std::uint64_t{0};
  std::uint64_t code_ = 0;
};

}  // namespace silpack
