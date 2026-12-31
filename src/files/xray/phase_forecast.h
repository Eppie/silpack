#pragma once

#include <array>
#include <cstddef>

#include "core/array.h"

namespace silpack::xray {

// Guesses the phase of a wave in the next row, given how likely each phase was in the rows so far.
// From one row to the next, the phase moves by some amounts more often than by others.
class PhaseForecast {
 public:
  explicit PhaseForecast(std::size_t phases);

  /// Takes the likelihoods for one more row.
  void add(Array<float> row);

  /// For each phase, the logarithm of how many times as likely it now is in the next row.
  const Array<float>& next() const { return next_; }

 private:
  struct Lag {
    std::size_t rows;
    Array<float> moves;  // how often the phase moved this far in as many rows
  };

  void learnPhaseShifts(Lag& lag) const;

  Array<Array<float>> rows_;
  std::array<Lag, 2> lags_;
  Array<float> next_;
};

}  // namespace silpack::xray
