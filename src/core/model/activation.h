#pragma once

#include <algorithm>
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

/// Turns logits into chances that add up to 1. Those that are more than `range` below the
/// highest count as if they were not.
inline void toChances(std::span<float> logits, float range) {
  if (logits.empty()) return;
  const float highest = largest(logits.data(), logits.size());
  const auto powers = [=]<typename Floats>(Floats x) {
    return exponential((x - Floats::all(highest)).atLeast(Floats::all(-range)));
  };
  constexpr std::size_t kSize = Float16::kSize;
  const std::size_t whole = logits.size() / kSize * kSize;
  Float16 total = Float16::zero();
  for (std::size_t i = 0; i < whole; i += kSize) {
    const Float16 x = powers(Float16::load(&logits[i]));
    x.store(&logits[i]);
    total = total + x;
  }
  float sumOfRest = 0.0f;
  if (whole < logits.size()) {
    float rest[kSize] = {};
    std::copy(logits.begin() + static_cast<std::ptrdiff_t>(whole), logits.end(), rest);
    powers(Float16::load(rest)).store(rest);
    for (std::size_t i = whole; i < logits.size(); ++i) sumOfRest += logits[i] = rest[i - whole];
  }
  const float scale = 1.0f / (sum(sumOfQuarters(total)) + sumOfRest);
  for (float& x : logits) x *= scale;
}

/// Changes `values` to their products with `factors`.
inline void multiply(std::span<float> values, std::span<const float> factors) {
  for (std::size_t i = 0; i < values.size(); ++i) values[i] *= factors[i];
}

}  // namespace silpack
