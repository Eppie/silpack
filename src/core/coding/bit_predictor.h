#pragma once

#include <cstdint>

namespace silpack {

/// P(bit == 1) scaled by 2^32. Must not be 0: neither bit is ever impossible.
using BitProbability32 = std::uint32_t;

// Estimates each bit of the stream from the bits before it. Bytes are fed in order,
// most significant bit first.
//
// The encoder and decoder each run their own predictor over the same bits, so an
// implementation must be fully deterministic.
class BitPredictor {
 public:
  virtual ~BitPredictor() = default;

  /// Probability that the next bit is 1.
  virtual BitProbability32 p1() const = 0;

  /// Learns the actual value of that bit and moves on to the next one.
  virtual void update(int bit) = 0;
};

}  // namespace silpack
