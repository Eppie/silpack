#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace silpack::xray {

// Guesses the phase of a wave in the next row, given how likely each phase was in the rows so far.
// From one row to the next, the phase moves by some amounts more often than by others.
class PhaseForecast {
 public:
  explicit PhaseForecast(std::size_t phases);

  /// Takes the likelihoods for one more row.
  void add(std::vector<float> row);

  /// For each phase, the logarithm of how many times as likely it now is in the next row.
  const std::vector<float>& next() const { return next_; }

 private:
  struct Lag {
    std::size_t rows;
    std::vector<float> moves;  // how often the phase moved this far in as many rows
  };

  void learnPhaseShifts(Lag& lag) const;

  std::vector<std::vector<float>> rows_;
  std::array<Lag, 2> lags_;
  std::vector<float> next_;
};

}  // namespace silpack::xray
