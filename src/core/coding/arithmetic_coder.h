#pragma once

#include <cstddef>
#include <cstdint>

#include "core/bytes.h"
#include "core/coding/bit_predictor.h"

namespace silpack {

// Binary arithmetic coder over the 64-bit interval [low, high]. Each bit narrows
// the interval in proportion to its probability; leading bytes on which both ends
// agree are final and get shifted out. The decoder may read seven lookahead
// zeros after the final byte. No extra padding is stored.

class ArithmeticEncoder {
 public:
  explicit ArithmeticEncoder(Bytes& output) : output_(output) {}

  /// Encodes `bit`, given the probability that it is 1.
  void encode(int bit, BitProbability32 p1);

  /// Writes the last byte. Call once, after the last bit.
  void finish();

 private:
  Bytes& output_;
  std::uint64_t low_ = 0;
  std::uint64_t high_ = ~std::uint64_t{0};
};

// A per-stream limit on decoded lengths, independent of model working memory.
inline constexpr std::size_t kDefaultDecodeLimit = std::size_t{1} << 30;

class ArithmeticDecoder {
 public:
  explicit ArithmeticDecoder(ByteView input, std::size_t limit = kDefaultDecodeLimit);

  std::size_t limit() const { return limit_; }
  /// Check a decoded byte count before allocating.
  std::size_t checkedSize(std::size_t bytes) const;
  /// Bytes that have not entered the arithmetic register yet.
  std::size_t unread() const { return position_ < input_.size() ? input_.size() - position_ : 0; }
  /// Check that the encoder's exact final byte was reached.
  void finish() const;

  /// Decodes one bit. `p1` must equal the value the encoder used for this bit.
  int decode(BitProbability32 p1);

 private:
  std::uint8_t nextByte();

  ByteView input_;
  std::size_t limit_;
  std::size_t position_ = 0;
  std::uint64_t low_ = 0;
  std::uint64_t high_ = ~std::uint64_t{0};
  std::uint64_t code_ = 0;
};

}  // namespace silpack
