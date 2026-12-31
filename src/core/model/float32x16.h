#pragma once

#include <cstddef>
#include <cstdint>

#include "core/model/float32x4.h"

namespace silpack {

// Float32xN holds N lanes of 32-bit floating-point values.

/// Twice as many numbers, for processors that have no registers of that size.
template <typename Half>
struct Twice {
  Half low, high;

  static constexpr std::size_t kSize = 2 * Half::kSize;
  static Twice zero() { return {Half::zero(), Half::zero()}; }
  static Twice all(float x) { return {Half::all(x), Half::all(x)}; }
  static Twice load(const float* from) { return {Half::load(from), Half::load(from + Half::kSize)}; }
  void store(float* to) const {
    low.store(to);
    high.store(to + Half::kSize);
  }
  Twice plusProduct(Twice a, Twice b) const {
    return {low.plusProduct(a.low, b.low), high.plusProduct(a.high, b.high)};
  }
  Twice operator+(Twice other) const { return {low + other.low, high + other.high}; }
  Twice operator-(Twice other) const { return {low - other.low, high - other.high}; }
  Twice operator*(Twice other) const { return {low * other.low, high * other.high}; }
  Twice operator/(Twice other) const { return {low / other.low, high / other.high}; }
  Twice squareRoot() const { return {low.squareRoot(), high.squareRoot()}; }
  Twice atLeast(Twice other) const { return {low.atLeast(other.low), high.atLeast(other.high)}; }
  Twice atMost(Twice other) const { return {low.atMost(other.low), high.atMost(other.high)}; }
  Twice twoToThe() const { return {low.twoToThe(), high.twoToThe()}; }
  Twice rounded() const { return {low.rounded(), high.rounded()}; }
  Half sumOfHalves() const { return low + high; }
};

#if defined(__AVX2__) && defined(__FMA__)

struct Float32x8 {
  __m256 v;

  static constexpr std::size_t kSize = 8;
  static Float32x8 zero() { return {_mm256_setzero_ps()}; }
  static Float32x8 all(float x) { return {_mm256_set1_ps(x)}; }
  static Float32x8 load(const float* from) { return {_mm256_loadu_ps(from)}; }
  void store(float* to) const { _mm256_storeu_ps(to, v); }
  Float32x8 plusProduct(Float32x8 a, Float32x8 b) const { return {_mm256_fmadd_ps(a.v, b.v, v)}; }
  Float32x8 operator+(Float32x8 other) const { return {_mm256_add_ps(v, other.v)}; }
  Float32x8 operator-(Float32x8 other) const { return {_mm256_sub_ps(v, other.v)}; }
  Float32x8 operator*(Float32x8 other) const { return {_mm256_mul_ps(v, other.v)}; }
  Float32x8 operator/(Float32x8 other) const { return {_mm256_div_ps(v, other.v)}; }
  Float32x8 squareRoot() const { return {_mm256_sqrt_ps(v)}; }
  Float32x8 atLeast(Float32x8 other) const { return {_mm256_max_ps(v, other.v)}; }
  Float32x8 atMost(Float32x8 other) const { return {_mm256_min_ps(v, other.v)}; }
  Float32x8 twoToThe() const {
    const __m256i exponent = _mm256_add_epi32(_mm256_cvttps_epi32(v), _mm256_set1_epi32(127));
    return {_mm256_castsi256_ps(_mm256_slli_epi32(exponent, 23))};
  }
  Float32x8 rounded() const {
    const __m256 half = _mm256_or_ps(_mm256_and_ps(v, _mm256_set1_ps(-0.0f)), _mm256_set1_ps(0.5f));
    return {_mm256_cvtepi32_ps(_mm256_cvttps_epi32(_mm256_add_ps(v, half)))};
  }
  Float32x4 sumOfHalves() const {
    return {_mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1))};
  }
};

#else
using Float32x8 = Twice<Float32x4>;
#endif

#if defined(__AVX512F__)

struct Float32x16 {
  __m512 v;

  static constexpr std::size_t kSize = 16;
  static Float32x16 zero() { return {_mm512_setzero_ps()}; }
  static Float32x16 all(float x) { return {_mm512_set1_ps(x)}; }
  static Float32x16 load(const float* from) { return {_mm512_loadu_ps(from)}; }
  void store(float* to) const { _mm512_storeu_ps(to, v); }
  Float32x16 plusProduct(Float32x16 a, Float32x16 b) const { return {_mm512_fmadd_ps(a.v, b.v, v)}; }
  Float32x16 operator+(Float32x16 other) const { return {_mm512_add_ps(v, other.v)}; }
  Float32x16 operator-(Float32x16 other) const { return {_mm512_sub_ps(v, other.v)}; }
  Float32x16 operator*(Float32x16 other) const { return {_mm512_mul_ps(v, other.v)}; }
  Float32x16 operator/(Float32x16 other) const { return {_mm512_div_ps(v, other.v)}; }
  Float32x16 squareRoot() const { return {_mm512_sqrt_ps(v)}; }
  Float32x16 atLeast(Float32x16 other) const { return {_mm512_max_ps(v, other.v)}; }
  Float32x16 atMost(Float32x16 other) const { return {_mm512_min_ps(v, other.v)}; }
  Float32x16 twoToThe() const {
    const __m512i exponent = _mm512_add_epi32(_mm512_cvttps_epi32(v), _mm512_set1_epi32(127));
    return {_mm512_castsi512_ps(_mm512_slli_epi32(exponent, 23))};
  }
  Float32x16 rounded() const {
    const __m512i sign = _mm512_and_si512(_mm512_castps_si512(v), _mm512_set1_epi32(INT32_MIN));
    const __m512 half = _mm512_castsi512_ps(_mm512_or_si512(sign, _mm512_castps_si512(_mm512_set1_ps(0.5f))));
    return {_mm512_cvtepi32_ps(_mm512_cvttps_epi32(_mm512_add_ps(v, half)))};
  }
};

#else
using Float32x16 = Twice<Float32x8>;
#endif

/// The sum of the four quarters: (first + second) + (third + fourth).
inline Float32x4 sumOfQuarters(Float32x16 x) {
#if defined(__AVX512F__)
  const __m256 low = _mm512_castps512_ps256(x.v);
  const __m256 high = _mm512_castps512_ps256(_mm512_shuffle_f32x4(x.v, x.v, 0x4E));
  return Float32x8{low}.sumOfHalves() + Float32x8{high}.sumOfHalves();
#else
  return x.low.sumOfHalves() + x.high.sumOfHalves();
#endif
}

/// The largest of at least one number.
inline float largest(const float* x, std::size_t count) {
  float result = x[0];
  std::size_t i = 0;
  if (count >= Float32x16::kSize) {
    Float32x16 most = Float32x16::load(x);
    for (i = Float32x16::kSize; i + Float32x16::kSize <= count; i += Float32x16::kSize)
      most = most.atLeast(Float32x16::load(x + i));
    float values[Float32x16::kSize];
    most.store(values);
    for (const float value : values) result = value > result ? value : result;
  }
  for (; i < count; ++i) result = x[i] > result ? x[i] : result;
  return result;
}

/// Calls `f` for all numbers from `begin` up to `end`, with the largest type that fits. The
/// count must be a multiple of 4. Only for work that treats each number separately.
template <typename Function>
void inVectors(std::size_t begin, std::size_t end, Function f) {
  for (; begin + Float32x16::kSize <= end; begin += Float32x16::kSize)
    f.template operator()<Float32x16>(begin);
  for (; begin < end; begin += Float32x4::kSize) f.template operator()<Float32x4>(begin);
}

/// The sum of the products of all pairs. The count must be a multiple of 4.
inline float dotProduct(const float* a, const float* b, std::size_t count) {
  // Each addition has to wait for the one before it in the same sum. With several sums, the
  // processor always has another one to work on.
  constexpr std::size_t kSize = Float32x16::kSize;
  Float32x16 sum0 = Float32x16::zero(), sum1 = sum0, sum2 = sum0, sum3 = sum0;
  std::size_t i = 0;
  for (; i + 4 * kSize <= count; i += 4 * kSize) {
    sum0 = sum0.plusProduct(Float32x16::load(a + i), Float32x16::load(b + i));
    sum1 = sum1.plusProduct(Float32x16::load(a + i + kSize), Float32x16::load(b + i + kSize));
    sum2 = sum2.plusProduct(Float32x16::load(a + i + 2 * kSize), Float32x16::load(b + i + 2 * kSize));
    sum3 = sum3.plusProduct(Float32x16::load(a + i + 3 * kSize), Float32x16::load(b + i + 3 * kSize));
  }
  for (; i + kSize <= count; i += kSize)
    sum0 = sum0.plusProduct(Float32x16::load(a + i), Float32x16::load(b + i));
  Float32x4 total = sumOfQuarters((sum0 + sum1) + (sum2 + sum3));
  for (; i < count; i += Float32x4::kSize)
    total = total.plusProduct(Float32x4::load(a + i), Float32x4::load(b + i));
  return sum(total);
}

}  // namespace silpack
