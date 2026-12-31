#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/array.h"
#include "core/model/gru_predictor.h"

namespace silpack {

// A GruPredictor with one output head for the next byte.
class ByteNetwork {
 public:
  /// options.tokenCount counts distinct hints. Each byte value gets an additional token.
  explicit ByteNetwork(const GruPredictor::Options& options);

  /// Takes in the next byte, and hints of the caller's about what comes after it.
  void next(std::uint8_t byte, std::span<const std::uint32_t> hints = {});
  /// The chance of each value of the next byte.
  std::span<const float> probabilities() const { return probabilities_; }

  GruPredictor& network() { return network_; }
  void continueFrom(ByteNetwork& other) {
    network_.continueFrom(other.network_);
    probabilities_ = network_.lastForecast();
  }

 private:
  GruPredictor network_;
  std::size_t outputHead_;
  std::span<const float> probabilities_;
  Array<std::uint32_t> tokens_;
};

}  // namespace silpack
