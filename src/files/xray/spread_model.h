#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "files/xray/local_average.h"

namespace silpack::xray {

// Learns how far off a prediction tends to be. The logarithm of the squared error is a weighted
// sum of clues: how far off the pixels nearby were, those of the same brightness, and so on.
class SpreadModel {
 public:
  explicit SpreadModel(std::size_t width);

  /// How far the pixel at (x, y) may be from the predicted value. `disagreement` is the mean
  /// squared difference between several predictions of it.
  float spread(std::size_t x, std::size_t y, float predicted, float disagreement);

  /// How far it was. For the same pixel as the last spread().
  void learn(float error);

 private:
  static constexpr std::size_t kClues = 14;
  static constexpr std::size_t kLevels = 512;

  using Clues = std::array<double, kClues>;

  void factorize();
  Clues solve(Clues target) const;

  struct Level {
    float total = 4000.0f;
    float weight = 2.0f;
  };

  std::array<LocalAverage, 4> squares_;    // of the errors
  std::array<LocalAverage, 4> surprises_;  // of the errors relative to the spread, squared
  std::vector<Level> levels_;              // squares by brightness

  Clues weights_{};
  std::array<Clues, kClues> products_{};  // of the clues so far
  std::array<Clues, kClues> factors_{};   // the Cholesky decomposition of that
  int untilFactorized_ = 0;

  // For the pixel at hand:
  std::size_t x_ = 0;
  std::size_t level_ = 0;
  Clues clues_{};
  float expectedSquare_ = 1.0f;
};

}  // namespace silpack::xray
