#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/model/sequence_network.h"

namespace silpack {

// A SequenceNetwork that reads a file one byte at a time and forecasts the next, for
// FileModel::byteForecast(). Slow, but it sees further back than contexts do.
class ByteNetwork {
 public:
  /// `options.tokens` is ignored: they are the 256 byte values.
  explicit ByteNetwork(const SequenceNetwork::Options& options);

  void next(std::uint8_t byte);
  /// The chance of each value of the next byte.
  std::span<const float> chances() const { return chances_; }

 private:
  SequenceNetwork network_;
  std::size_t output_;
  std::span<const float> chances_;
};

}  // namespace silpack
