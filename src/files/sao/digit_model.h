#pragma once

#include <array>
#include <cstddef>

#include "core/symbols/cdf_symbol_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/sao/star.h"

namespace silpack::sao {

// The two last digits are related. A star that follows the old catalog's rule in right
// ascension is likely to follow it in declination as well. Calibrate the grid's estimate
// jointly with how much the other coordinate agreed with it.
class DigitModel {
 public:
  int code(SymbolCoder& coder, const DiscreteDistribution& grid, Coordinate coordinate, const Star& star,
           int digit);

 private:
  // Four ways of sharpening the grid's estimate. Each adds a multiple of a function of
  // the chance to its logarithm, from the most likely digit down to the tails.
  using Inputs = std::array<float, 4>;
  struct Fit {
    Inputs weights{};
    Inputs curvature{};
  };

  float firstDigitProbability_ = 0.1f;
  Fit common_;
  std::array<Fit, 256> byType_;
  std::array<Fit, 151> byTenths_;
  std::array<Fit, 37> byBand_;
  std::array<std::array<Fit, 8>, 37> byBandMagnitude_;
  std::array<std::array<Fit, 16>, 19> byZoneSpeed_;
  std::array<std::array<Fit, 12>, 8> byMagnitudeFirst_;
  std::array<std::array<Fit, 256>, 8> byMagnitudeType_;
  std::array<Fit, 8> byMagnitude_;
  std::array<Fit, 19> byZone_;
  std::array<Fit, 10> byPeak_;
  std::array<Fit, 12> byFirst_;
  std::array<Fit, 16> bySpeed_;
  std::array<std::array<Fit, 8>, 19> byZoneMagnitude_;
  std::array<std::array<Fit, 12>, 19> byZoneFirst_;
  std::array<std::array<Fit, 12>, 10> byPeakFirst_;
};

}  // namespace silpack::sao
