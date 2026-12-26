#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

namespace silpack {

// Predictions are combined as logits: 0 means no idea, large positive means surely 1,
// large negative means surely 0.
//
// The logarithm and exponential here use nothing but basic arithmetic, which gives the
// same result on every computer. The ones of the standard library may differ from one
// system to the next, and then one could not decompress what the other compressed. They
// are also simple enough for the compiler to handle several numbers at once.

inline constexpr float kMaxLogit = 14.0f;

/// The natural logarithm of a positive number.
inline float naturalLog(float x) {
  // Split x into m * 2^e, with m between about 0.7 and 1.4.
  constexpr std::int32_t kSqrtHalf = 0x3F3504F3;
  const auto bits = std::bit_cast<std::int32_t>(x);
  const std::int32_t e = (bits - kSqrtHalf) >> 23;
  const float f = std::bit_cast<float>(bits - e * (1 << 23)) - 1.0f;
  // log(1 + f), as a polynomial that is off by at most 0.000002.
  float sum = -0.134407998f;
  sum = sum * f + 0.21937019f;
  sum = sum * f - 0.255722027f;
  sum = sum * f + 0.33273853f;
  sum = sum * f - 0.499824883f;
  return f + f * f * sum + static_cast<float>(e) * 0.69314718f;
}

/// e to the power of x, for x between -80 and 80.
inline float exponential(float x) {
  // e^x = 2^n * e^r, with r between about -0.35 and 0.35.
  const float scaled = x * 1.44269504f;
  const auto n = static_cast<std::int32_t>(scaled + (scaled < 0.0f ? -0.5f : 0.5f));
  const float r = x - static_cast<float>(n) * 0.693359375f + static_cast<float>(n) * 2.12194440e-4f;
  float sum = 1.9875691500e-4f;
  sum = sum * r + 1.3981999507e-3f;
  sum = sum * r + 8.3334519073e-3f;
  sum = sum * r + 4.1665795894e-2f;
  sum = sum * r + 1.6666665459e-1f;
  sum = sum * r + 5.0000001201e-1f;
  const float power = r * r * sum + r + 1.0f;
  return power * std::bit_cast<float>((n + 127) * (1 << 23));
}

inline float logit(float p) { return naturalLog(p / (1.0f - p)); }
inline float logistic(float x) { return 1.0f / (1.0f + exponential(-x)); }

/// Replaces each probability by its logit.
inline void toLogits(std::span<float> values) {
  float* const v = values.data();
  const std::size_t count = values.size();
  for (std::size_t i = 0; i < count; ++i) v[i] = logit(v[i]);
}

}  // namespace silpack
