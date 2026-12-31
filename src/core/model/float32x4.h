#pragma once

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__) && defined(__FMA__)
#include <immintrin.h>
#endif

namespace silpack {

// Four floats that are handled at once. All versions give exactly the same results. Compilers
// can do this by themselves in simple loops, but tend to keep running sums in memory.
#if defined(__ARM_NEON)

struct Float32x4 {
  float32x4_t v;

  static constexpr std::size_t kSize = 4;
  static Float32x4 zero() { return {vdupq_n_f32(0.0f)}; }
  static Float32x4 all(float x) { return {vdupq_n_f32(x)}; }
  static Float32x4 load(const float* from) { return {vld1q_f32(from)}; }
  void store(float* to) const { vst1q_f32(to, v); }
  /// this + a * b, rounded once.
  Float32x4 plusProduct(Float32x4 a, Float32x4 b) const { return {vfmaq_f32(v, a.v, b.v)}; }
  Float32x4 operator+(Float32x4 other) const { return {vaddq_f32(v, other.v)}; }
  Float32x4 operator-(Float32x4 other) const { return {vsubq_f32(v, other.v)}; }
  Float32x4 operator*(Float32x4 other) const { return {vmulq_f32(v, other.v)}; }
  Float32x4 operator/(Float32x4 other) const { return {vdivq_f32(v, other.v)}; }
  Float32x4 squareRoot() const { return {vsqrtq_f32(v)}; }
  Float32x4 atLeast(Float32x4 other) const { return {vmaxq_f32(v, other.v)}; }
  Float32x4 atMost(Float32x4 other) const { return {vminq_f32(v, other.v)}; }
  /// 2 to the power of each number, which must be whole and from -126 to 127.
  Float32x4 twoToThe() const {
    return {vreinterpretq_f32_s32(vshlq_n_s32(vaddq_s32(vcvtq_s32_f32(v), vdupq_n_s32(127)), 23))};
  }
  /// The nearest whole numbers. The numbers must be less than 2^31 from zero.
  Float32x4 rounded() const {
    const float32x4_t half = vbslq_f32(vdupq_n_u32(0x80000000), v, vdupq_n_f32(0.5f));
    return {vcvtq_f32_s32(vcvtq_s32_f32(vaddq_f32(v, half)))};
  }
};

#elif defined(__SSE2__) && defined(__FMA__)

struct Float32x4 {
  __m128 v;

  static constexpr std::size_t kSize = 4;
  static Float32x4 zero() { return {_mm_setzero_ps()}; }
  static Float32x4 all(float x) { return {_mm_set1_ps(x)}; }
  static Float32x4 load(const float* from) { return {_mm_loadu_ps(from)}; }
  void store(float* to) const { _mm_storeu_ps(to, v); }
  Float32x4 plusProduct(Float32x4 a, Float32x4 b) const { return {_mm_fmadd_ps(a.v, b.v, v)}; }
  Float32x4 operator+(Float32x4 other) const { return {_mm_add_ps(v, other.v)}; }
  Float32x4 operator-(Float32x4 other) const { return {_mm_sub_ps(v, other.v)}; }
  Float32x4 operator*(Float32x4 other) const { return {_mm_mul_ps(v, other.v)}; }
  Float32x4 operator/(Float32x4 other) const { return {_mm_div_ps(v, other.v)}; }
  Float32x4 squareRoot() const { return {_mm_sqrt_ps(v)}; }
  Float32x4 atLeast(Float32x4 other) const { return {_mm_max_ps(v, other.v)}; }
  Float32x4 atMost(Float32x4 other) const { return {_mm_min_ps(v, other.v)}; }
  Float32x4 twoToThe() const {
    return {_mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(_mm_cvttps_epi32(v), _mm_set1_epi32(127)), 23))};
  }
  Float32x4 rounded() const {
    const __m128 half = _mm_or_ps(_mm_and_ps(v, _mm_set1_ps(-0.0f)), _mm_set1_ps(0.5f));
    return {_mm_cvtepi32_ps(_mm_cvttps_epi32(_mm_add_ps(v, half)))};
  }
};

#else

struct Float32x4 {
  float v[4];

  static constexpr std::size_t kSize = 4;
  static Float32x4 zero() { return all(0.0f); }
  static Float32x4 all(float x) { return {{x, x, x, x}}; }
  static Float32x4 load(const float* from) { return {{from[0], from[1], from[2], from[3]}}; }
  void store(float* to) const {
    for (std::size_t i = 0; i < 4; ++i) to[i] = v[i];
  }
  Float32x4 plusProduct(Float32x4 a, Float32x4 b) const {
    Float32x4 result;
    for (std::size_t i = 0; i < 4; ++i) result.v[i] = std::fma(a.v[i], b.v[i], v[i]);
    return result;
  }
  Float32x4 operator+(Float32x4 other) const {
    return combine(other, [](float a, float b) { return a + b; });
  }
  Float32x4 operator-(Float32x4 other) const {
    return combine(other, [](float a, float b) { return a - b; });
  }
  Float32x4 operator*(Float32x4 other) const {
    return combine(other, [](float a, float b) { return a * b; });
  }
  Float32x4 operator/(Float32x4 other) const {
    return combine(other, [](float a, float b) { return a / b; });
  }
  Float32x4 squareRoot() const {
    return change([](float x) { return std::sqrt(x); });
  }
  Float32x4 atLeast(Float32x4 other) const {
    return combine(other, [](float a, float b) { return a > b ? a : b; });
  }
  Float32x4 atMost(Float32x4 other) const {
    return combine(other, [](float a, float b) { return a < b ? a : b; });
  }
  Float32x4 twoToThe() const {
    return change([](float x) { return std::bit_cast<float>((static_cast<std::int32_t>(x) + 127) << 23); });
  }
  Float32x4 rounded() const {
    return change([](float x) {
      return static_cast<float>(static_cast<std::int32_t>(x + (std::signbit(x) ? -0.5f : 0.5f)));
    });
  }

 private:
  template <typename Function>
  Float32x4 change(Function f) const {
    return {{f(v[0]), f(v[1]), f(v[2]), f(v[3])}};
  }
  template <typename Function>
  Float32x4 combine(Float32x4 other, Function f) const {
    return {{f(v[0], other.v[0]), f(v[1], other.v[1]), f(v[2], other.v[2]), f(v[3], other.v[3])}};
  }
};

#endif

/// The sum of the four numbers.
inline float sum(Float32x4 x) {
  float values[4];
  x.store(values);
  return (values[0] + values[1]) + (values[2] + values[3]);
}

/// The sums of each of the four, added in the same order as by sum().
inline Float32x4 sums(Float32x4 a, Float32x4 b, Float32x4 c, Float32x4 d) {
#if defined(__ARM_NEON)
  return {vpaddq_f32(vpaddq_f32(a.v, b.v), vpaddq_f32(c.v, d.v))};
#elif defined(__SSE2__) && defined(__FMA__)
  return {_mm_hadd_ps(_mm_hadd_ps(a.v, b.v), _mm_hadd_ps(c.v, d.v))};
#else
  return {{sum(a), sum(b), sum(c), sum(d)}};
#endif
}

/// Float32x4, or one of the larger types in float16.h.
template <typename T>
concept Vector = requires(T x) { x.twoToThe(); };

/// e to the power of each number. Beyond -80 and 80, the result is that for -80 and 80.
template <Vector Floats>
Floats exponential(Floats x) {
  x = x.atLeast(Floats::all(-80.0f)).atMost(Floats::all(80.0f));
  const Floats n = (x * Floats::all(1.44269504f)).rounded();
  const Floats r = x.plusProduct(n, Floats::all(-0.693359375f)).plusProduct(n, Floats::all(2.12194440e-4f));
  Floats total = Floats::all(1.9875691500e-4f);
  for (const float next : {1.3981999507e-3f, 8.3334519073e-3f, 4.1665795894e-2f, 1.6666665459e-1f,
                           5.0000001201e-1f, 1.0f, 1.0f}) {
    total = Floats::all(next).plusProduct(total, r);
  }
  return total * n.twoToThe();
}

template <Vector Floats>
Floats squash(Floats x) {
  const Floats one = Floats::all(1.0f);
  return one / (one + exponential(Floats::zero() - x));
}

}  // namespace silpack
