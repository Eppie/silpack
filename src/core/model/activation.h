#pragma once

#include <algorithm>
#include <cstddef>
#include <span>

#include "core/model/float32x16.h"

namespace silpack {

// The Swish activation maps each x to x * squash(1.7x).

inline constexpr float kSwishBeta = 1.7f;

/// The number of values must be a multiple of 4.
inline void applySwish(std::span<float> values) {
  inVectors(0, values.size(), [=]<typename Floats>(std::size_t i) {
    const Floats x = Floats::load(&values[i]);
    (x * squash(x * Floats::all(kSwishBeta))).store(&values[i]);
  });
}

/// Also save each derivative with respect to the preactivation for the backward pass.
inline void applySwish(std::span<float> values, std::span<float> derivatives) {
  inVectors(0, values.size(), [=]<typename Floats>(std::size_t i) {
    const Floats x = Floats::load(&values[i]);
    const Floats scaled = x * Floats::all(kSwishBeta);
    const Floats share = squash(scaled);
    (x * share).store(&values[i]);
    (share + scaled * share * (Floats::all(1.0f) - share)).store(&derivatives[i]);
  });
}

/// Apply softmax in place, limiting each logit's gap from the maximum to `maxLogitGap`.
inline void softmaxInPlace(std::span<float> logits, float maxLogitGap) {
  if (logits.empty()) return;
  const float highest = largest(logits.data(), logits.size());
  const auto powers = [=]<typename Floats>(Floats x) {
    return exponential((x - Floats::all(highest)).atLeast(Floats::all(-maxLogitGap)));
  };
  constexpr std::size_t kSize = Float32x16::kSize;
  const std::size_t whole = logits.size() / kSize * kSize;
  Float32x16 total = Float32x16::zero();
  for (std::size_t i = 0; i < whole; i += kSize) {
    const Float32x16 x = powers(Float32x16::load(&logits[i]));
    x.store(&logits[i]);
    total = total + x;
  }
  float sumOfRest = 0.0f;
  if (whole < logits.size()) {
    float rest[kSize] = {};
    std::copy(logits.begin() + static_cast<std::ptrdiff_t>(whole), logits.end(), rest);
    powers(Float32x16::load(rest)).store(rest);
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
