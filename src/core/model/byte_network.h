#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/model/sequence_network.h"

namespace silpack {

// A SequenceNetwork that reads a file one byte at a time and forecasts the next, for
// FileModel::byteForecast(). Slow, but it sees further back than contexts do.
class ByteNetwork {
 public:
  /// `options.tokens` is how many different hints there are; the byte values come on top.
  explicit ByteNetwork(const SequenceNetwork::Options& options);

  /// Takes in the next byte, and hints of the caller's about what comes after it.
  void next(std::uint8_t byte, std::span<const std::uint32_t> hints = {});
  /// The chance of each value of the next byte.
  std::span<const float> chances() const { return chances_; }

  SequenceNetwork& network() { return network_; }
  void continueFrom(ByteNetwork& other) {
    network_.continueFrom(other.network_);
    chances_ = network_.lastForecast();
  }

 private:
  SequenceNetwork network_;
  std::size_t output_;
  std::span<const float> chances_;
  std::vector<std::uint32_t> tokens_;
};

}  // namespace silpack
