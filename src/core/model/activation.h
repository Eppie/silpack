#pragma once

#include <cstddef>
#include <span>

#include "core/model/float4.h"

namespace silpack {

// What happens to the numbers between the layers of a neural network: x becomes x * logistic(1.7x).
// This keeps large numbers, and brings negative ones close to 0. Without something like it, a
// network could learn nothing but weighted sums.

inline constexpr float kActivationSteepness = 1.7f;

/// The number of values must be a multiple of 4.
inline void activate(std::span<float> values) {
  for (std::size_t i = 0; i < values.size(); i += 4) {
    const Float4 x = Float4::load(&values[i]);
    (x * logistic(x * Float4::all(kActivationSteepness))).store(&values[i]);
  }
}

/// This also tells how fast each result changes with x.
inline void activate(std::span<float> values, std::span<float> slopes) {
  const Float4 one = Float4::all(1.0f);
  for (std::size_t i = 0; i < values.size(); i += 4) {
    const Float4 x = Float4::load(&values[i]);
    const Float4 scaled = x * Float4::all(kActivationSteepness);
    const Float4 share = logistic(scaled);
    (x * share).store(&values[i]);
    (share + scaled * share * (one - share)).store(&slopes[i]);
  }
}

/// Changes `values` to their products with `factors`.
inline void multiply(std::span<float> values, std::span<const float> factors) {
  for (std::size_t i = 0; i < values.size(); ++i) values[i] *= factors[i];
}

}  // namespace silpack
