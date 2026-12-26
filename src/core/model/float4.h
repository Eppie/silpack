#pragma once

#include <cmath>
#include <cstddef>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__) && defined(__FMA__)
#include <immintrin.h>
#endif

namespace silpack {

// Four floats that are handled at once. All versions give exactly the same results. Compilers
// can do this by themselves in simple loops, but tend to keep running sums in memory.
#if defined(__ARM_NEON)

struct Float4 {
  float32x4_t v;

  static Float4 zero() { return {vdupq_n_f32(0.0f)}; }
  static Float4 all(float x) { return {vdupq_n_f32(x)}; }
  static Float4 load(const float* from) { return {vld1q_f32(from)}; }
  void store(float* to) const { vst1q_f32(to, v); }
  /// this + a * b, rounded once.
  Float4 plusProduct(Float4 a, Float4 b) const { return {vfmaq_f32(v, a.v, b.v)}; }
  Float4 operator+(Float4 other) const { return {vaddq_f32(v, other.v)}; }
};

#elif defined(__SSE2__) && defined(__FMA__)

struct Float4 {
  __m128 v;

  static Float4 zero() { return {_mm_setzero_ps()}; }
  static Float4 all(float x) { return {_mm_set1_ps(x)}; }
  static Float4 load(const float* from) { return {_mm_loadu_ps(from)}; }
  void store(float* to) const { _mm_storeu_ps(to, v); }
  Float4 plusProduct(Float4 a, Float4 b) const { return {_mm_fmadd_ps(a.v, b.v, v)}; }
  Float4 operator+(Float4 other) const { return {_mm_add_ps(v, other.v)}; }
};

#else

struct Float4 {
  float v[4];

  static Float4 zero() { return all(0.0f); }
  static Float4 all(float x) { return {{x, x, x, x}}; }
  static Float4 load(const float* from) { return {{from[0], from[1], from[2], from[3]}}; }
  void store(float* to) const {
    for (std::size_t i = 0; i < 4; ++i) to[i] = v[i];
  }
  Float4 plusProduct(Float4 a, Float4 b) const {
    Float4 result;
    for (std::size_t i = 0; i < 4; ++i) result.v[i] = std::fma(a.v[i], b.v[i], v[i]);
    return result;
  }
  Float4 operator+(Float4 other) const {
    Float4 result;
    for (std::size_t i = 0; i < 4; ++i) result.v[i] = v[i] + other.v[i];
    return result;
  }
};

#endif

}  // namespace silpack
