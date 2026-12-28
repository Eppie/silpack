#pragma once

#include <cstddef>
#include <span>

#include "core/model/float16.h"

namespace silpack {

// What happens to the numbers between the layers of a neural network: x becomes x * logistic(1.7x).
// This keeps large numbers, and brings negative ones close to 0. Without something like it, a
// network could learn nothing but weighted sums.

inline constexpr float kActivationSteepness = 1.7f;

/// The number of values must be a multiple of 4.
inline void activate(std::span<float> values) {
  inVectors(0, values.size(), [=]<typename Floats>(std::size_t i) {
    const Floats x = Floats::load(&values[i]);
    (x * logistic(x * Floats::all(kActivationSteepness))).store(&values[i]);
  });
}

/// This also tells how fast each result changes with x.
inline void activate(std::span<float> values, std::span<float> slopes) {
  inVectors(0, values.size(), [=]<typename Floats>(std::size_t i) {
    const Floats x = Floats::load(&values[i]);
    const Floats scaled = x * Floats::all(kActivationSteepness);
    const Floats share = logistic(scaled);
    (x * share).store(&values[i]);
    (share + scaled * share * (Floats::all(1.0f) - share)).store(&slopes[i]);
  });
}

/// Changes `values` to their products with `factors`.
inline void multiply(std::span<float> values, std::span<const float> factors) {
  for (std::size_t i = 0; i < values.size(); ++i) values[i] *= factors[i];
}

}  // namespace silpack
