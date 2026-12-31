#include "files/mr/logistic_mixture.h"

#include <algorithm>

#include "core/model/float32x4.h"

namespace silpack::mr {
namespace {

// Where the curves are to begin with, in units.
constexpr std::array<float, LogisticMixture::kComponents> kFirstCenters = {-1.0f, -0.7f, -0.4f, -0.1f,
                                                                           0.1f,  0.4f,  0.7f,  1.0f};
constexpr float kFirstWidth = -0.6f;  // as a logarithm
constexpr float kMinWidth = 0.03f;
constexpr float kMinProbability = 1e-6f;
constexpr float kMaxSlope = 4.0f;

}  // namespace

LogisticMixture::LogisticMixture(const float* parameters, float center, float unit) {
  const float highest = *std::max_element(parameters, parameters + kComponents);
  float total = 0.0f;
  for (std::size_t i = 0; i < kComponents; i += 4) {
    const Float32x4 weight = exponential(Float32x4::load(parameters + i) - Float32x4::all(highest));
    weight.store(&weights_[i]);
    total += sum(weight);
    Float32x4::all(center)
        .plusProduct(
            Float32x4::load(parameters + kComponents + i) + Float32x4::load(kFirstCenters.data() + i),
            Float32x4::all(unit))
        .store(&centers_[i]);
    const Float32x4 width = (Float32x4::load(parameters + 2 * kComponents + i) + Float32x4::all(kFirstWidth))
                                .atLeast(Float32x4::all(-8.0f))
                                .atMost(Float32x4::all(5.0f));
    (Float32x4::all(1.0f) / Float32x4::all(kMinWidth).plusProduct(exponential(width), Float32x4::all(unit)))
        .store(&inverseScales_[i]);
  }
  for (float& weight : weights_) weight /= total;
}

float LogisticMixture::cdf(float x) const {
  float total = 0.0f;
  for (std::size_t i = 0; i < kComponents; i += 4) {
    const Float32x4 position =
        (Float32x4::all(x) - Float32x4::load(&centers_[i])) * Float32x4::load(&inverseScales_[i]);
    total += sum(Float32x4::load(&weights_[i]) * squash(position));
  }
  return total;
}

void LogisticMixture::findSlopes(const float* parameters, float center, float unit, float value,
                                 float* slopes) {
  const LogisticMixture mixture(parameters, center, unit);
  const Float32x4 one = Float32x4::all(1.0f);
  // Each curve gives the value the chance `share`. The other two are how that changes with the
  // center and with the logarithm of the width.
  std::array<Float32x4, kComponents / 4> share;
  std::array<Float32x4, kComponents / 4> byCenter;
  std::array<Float32x4, kComponents / 4> byWidth;
  float probability = kMinProbability;
  for (std::size_t i = 0; i < kComponents / 4; ++i) {
    const Float32x4 inverseScale = Float32x4::load(&mixture.inverseScales_[4 * i]);
    const Float32x4 middle = Float32x4::load(&mixture.centers_[4 * i]);
    const Float32x4 high = (Float32x4::all(value + 0.5f) - middle) * inverseScale;
    const Float32x4 low = (Float32x4::all(value - 0.5f) - middle) * inverseScale;
    const Float32x4 belowHigh = squash(high);
    // Nothing is less than 0, so 0 stands for all of that.
    const Float32x4 belowLow = value > 0.0f ? squash(low) : Float32x4::zero();
    const Float32x4 densityHigh = belowHigh * (one - belowHigh);
    const Float32x4 densityLow = belowLow * (one - belowLow);
    share[i] = belowHigh - belowLow;
    byCenter[i] = (densityHigh - densityLow) * inverseScale * Float32x4::all(unit);
    byWidth[i] = (high * densityHigh - low * densityLow) * (one - inverseScale * Float32x4::all(kMinWidth));
    probability += sum(share[i] * Float32x4::load(&mixture.weights_[4 * i]));
  }
  const Float32x4 scale = Float32x4::all(1.0f / probability);
  const auto store = [](Float32x4 slope, float* to) {
    slope.atMost(Float32x4::all(kMaxSlope)).atLeast(Float32x4::all(-kMaxSlope)).store(to);
  };
  for (std::size_t i = 0; i < kComponents / 4; ++i) {
    const Float32x4 weight = Float32x4::load(&mixture.weights_[4 * i]);
    const Float32x4 relative = weight * scale;
    store(weight - relative * share[i], slopes + 4 * i);
    store(relative * byCenter[i], slopes + kComponents + 4 * i);
    store(relative * byWidth[i], slopes + 2 * kComponents + 4 * i);
  }
  std::fill(slopes + 3 * kComponents, slopes + kParameters, 0.0f);
}

}  // namespace silpack::mr
