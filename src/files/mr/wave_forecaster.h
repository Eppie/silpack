#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "files/mr/scanner.h"
#include "files/mr/slice.h"

namespace silpack::mr {

// Forecasts a pixel as a weighted sum of its neighbors. The weights are not learned, but follow
// from how the scanner works.
//
// An image consists of waves, and the scanner only sees those up to some frequency. So its pixels
// depend on each other: only about one in four is new. How exactly they do depends on how they were
// interpolated, because that changes the strength of each wave. There is a table with the best
// weights for every way to interpolate.
//
// The weights also depend on how strong each wave is, compared to the noise. Both parts of the complex wave
// contribute to the brightness. The forecasts differ in how much of each part they expect to see.
class WaveForecaster {
 public:
  static constexpr std::size_t kForecasts = 6;
  using Forecasts = std::array<float, kForecasts>;

  /// Works out the table, which takes a few seconds. `width` is that of the slices.
  explicit WaveForecaster(std::size_t width);

  /// Forecasts the pixel at `at`.
  Forecasts predict(const float* at, const Origin& origin);

 private:
  static constexpr std::size_t kNeighbors = 112;

  void findWeights(std::size_t entry, float* weights, bool directional) const;

  std::vector<Place> places_;  // of the neighbors, then the pixel itself
  std::vector<std::ptrdiff_t> offsets_;
  std::vector<float> weights_;
  std::ptrdiff_t stride_;
  // The coding thread builds these only for interpolation bins used in bright areas.
  std::vector<std::vector<float>> directional_;
};

}  // namespace silpack::mr
