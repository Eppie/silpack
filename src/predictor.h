#pragma once

#include <cstdint>
#include <memory>

namespace xmlpack {

/// P(bit == 1) scaled by 2^16. Must be in [1, 65535]: neither bit is ever impossible.
using Probability = std::uint16_t;

// Estimates each bit of the stream from the bits before it. Bytes are fed in order,
// most significant bit first.
//
// The encoder and decoder each run their own predictor over the same bits, so an
// implementation must be fully deterministic.
class Predictor {
 public:
  virtual ~Predictor() = default;

  /// Probability that the next bit is 1.
  virtual Probability p1() const = 0;

  /// Learns the actual value of that bit and moves on to the next one.
  virtual void update(int bit) = 0;
};

/// The predictor the codec uses.
std::unique_ptr<Predictor> makePredictor();

}  // namespace xmlpack
