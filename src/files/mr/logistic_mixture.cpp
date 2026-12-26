#include "files/mr/logistic_mixture.h"

#include <algorithm>

#include "core/model/float4.h"

namespace silpack::mr {
namespace {

// Where the curves are to begin with, in units.
constexpr std::array<float, LogisticMixture::kCurves> kFirstCenters = {-1.0f, -0.7f, -0.4f, -0.1f,
                                                                       0.1f,  0.4f,  0.7f,  1.0f};
constexpr float kFirstWidth = -0.6f;  // as a logarithm
constexpr float kMinWidth = 0.03f;
constexpr float kMinChance = 1e-6f;
constexpr float kMaxSlope = 4.0f;

}  // namespace

LogisticMixture::LogisticMixture(const float* parameters, float center, float unit) {
  const float highest = *std::max_element(parameters, parameters + kCurves);
  float total = 0.0f;
  for (std::size_t i = 0; i < kCurves; i += 4) {
    const Float4 weight = exponential(Float4::load(parameters + i) - Float4::all(highest));
    weight.store(&weights_[i]);
    total += sum(weight);
    Float4::all(center)
        .plusProduct(Float4::load(parameters + kCurves + i) + Float4::load(kFirstCenters.data() + i),
                     Float4::all(unit))
        .store(&centers_[i]);
    const Float4 width = (Float4::load(parameters + 2 * kCurves + i) + Float4::all(kFirstWidth))
                             .atLeast(Float4::all(-8.0f))
                             .atMost(Float4::all(5.0f));
    (Float4::all(1.0f) / Float4::all(kMinWidth).plusProduct(exponential(width), Float4::all(unit)))
        .store(&steepness_[i]);
  }
  for (float& weight : weights_) weight /= total;
}

float LogisticMixture::below(float x) const {
  float total = 0.0f;
  for (std::size_t i = 0; i < kCurves; i += 4) {
    const Float4 position = (Float4::all(x) - Float4::load(&centers_[i])) * Float4::load(&steepness_[i]);
    total += sum(Float4::load(&weights_[i]) * logistic(position));
  }
  return total;
}

void LogisticMixture::findSlopes(const float* parameters, float center, float unit, float value,
                                 float* slopes) {
  const LogisticMixture mixture(parameters, center, unit);
  const Float4 one = Float4::all(1.0f);
  // Each curve gives the value the chance `share`. The other two are how that changes with the
  // center and with the logarithm of the width.
  std::array<Float4, kCurves / 4> share;
  std::array<Float4, kCurves / 4> byCenter;
  std::array<Float4, kCurves / 4> byWidth;
  float chance = kMinChance;
  for (std::size_t i = 0; i < kCurves / 4; ++i) {
    const Float4 steepness = Float4::load(&mixture.steepness_[4 * i]);
    const Float4 middle = Float4::load(&mixture.centers_[4 * i]);
    const Float4 high = (Float4::all(value + 0.5f) - middle) * steepness;
    const Float4 low = (Float4::all(value - 0.5f) - middle) * steepness;
    const Float4 belowHigh = logistic(high);
    // Nothing is less than 0, so 0 stands for all of that.
    const Float4 belowLow = value > 0.0f ? logistic(low) : Float4::zero();
    const Float4 densityHigh = belowHigh * (one - belowHigh);
    const Float4 densityLow = belowLow * (one - belowLow);
    share[i] = belowHigh - belowLow;
    byCenter[i] = (densityHigh - densityLow) * steepness * Float4::all(unit);
    byWidth[i] = (high * densityHigh - low * densityLow) * (one - steepness * Float4::all(kMinWidth));
    chance += sum(share[i] * Float4::load(&mixture.weights_[4 * i]));
  }
  const Float4 scale = Float4::all(1.0f / chance);
  const auto store = [](Float4 slope, float* to) {
    slope.atMost(Float4::all(kMaxSlope)).atLeast(Float4::all(-kMaxSlope)).store(to);
  };
  for (std::size_t i = 0; i < kCurves / 4; ++i) {
    const Float4 weight = Float4::load(&mixture.weights_[4 * i]);
    const Float4 relative = weight * scale;
    store(weight - relative * share[i], slopes + 4 * i);
    store(relative * byCenter[i], slopes + kCurves + 4 * i);
    store(relative * byWidth[i], slopes + 2 * kCurves + 4 * i);
  }
  std::fill(slopes + 3 * kCurves, slopes + kParameters, 0.0f);
}

}  // namespace silpack::mr
