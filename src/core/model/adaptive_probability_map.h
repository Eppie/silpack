#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

#include "core/array.h"
#include "core/attributes.h"
#include "core/memory.h"
#include "core/model/stretch_squash.h"

namespace silpack {

// Adaptive probability map (APM) for secondary symbol estimation (SSE).
// Each context has a curve sampled at equally spaced input log-odds. Interpolate
// two neighboring probabilities and update both after observing the bit.
class AdaptiveProbabilityMap {
 public:
  static constexpr float kDefaultRate = 0.02f;

  [[gnu::noinline]] explicit AdaptiveProbabilityMap(std::size_t contextCount, float rate = kDefaultRate)
      : rate_(rate), curves_(contextCount, initialCurve()) {}

  /// Asks for the memory that predict() is going to need.
  void prefetch(std::size_t context) const {
    const auto* const curve = reinterpret_cast<const char*>(&curves_[context]);
    for (std::size_t i = 0; i < sizeof(Curve); i += kCacheLine) __builtin_prefetch(curve + i, 1);
  }

  /// Returns the corrected probability of a 1.
  float predict(float predictedLogOdds, std::size_t context) {
    const float x = std::clamp(predictedLogOdds / kSpacing + kCenter, 0.0f, 2 * kCenter - 0.001f);
    const auto lowerIndex = static_cast<std::size_t>(x);
    interpolationWeight_ = x - static_cast<float>(lowerIndex);
    context_ = context;
    lowerIndex_ = lowerIndex;
    const auto* point = &curves_[context][lowerIndex];
    return point[0] * (1.0f - interpolationWeight_) + point[1] * interpolationWeight_;
  }

  /// Trains the points that the last predict() used.
  void update(int bit) {
    auto* point = &curves_[context_][lowerIndex_];
    const float target = static_cast<float>(bit);
    point[0] += (target - point[0]) * rate_ * (1.0f - interpolationWeight_);
    point[1] += (target - point[1]) * rate_ * interpolationWeight_;
  }

  /// Becomes a copy of an adaptive probability map of the same size.
  void continueFrom(const AdaptiveProbabilityMap& other) { *this = other; }

 private:
  static constexpr std::size_t kPoints = 33;
  static constexpr float kCenter = 16.0f;
  static constexpr float kSpacing = 0.75f;

  using Curve = std::array<float, kPoints>;
  static Curve initialCurve() {
    Curve curve;
    for (std::size_t i = 0; i < kPoints; ++i) {
      curve[i] = squash((static_cast<float>(i) - kCenter) * kSpacing);
    }
    return curve;
  }

  float rate_;
  AlignedVector<Curve> curves_;
  // Keep the pending update relative to its curve when copying a trained model.
  std::size_t context_ = 0;
  std::size_t lowerIndex_ = 0;
  float interpolationWeight_ = 0.0f;
};

/// Construct each map in place so that the large tables never need a temporary copy.
SILPACK_MINSIZE [[gnu::noinline]] inline Array<AdaptiveProbabilityMap> makeProbabilityMaps(
    std::size_t count, std::size_t contexts, float rate = AdaptiveProbabilityMap::kDefaultRate) {
  Array<AdaptiveProbabilityMap> maps;
  maps.reserve(count);
  for (std::size_t i = 0; i < count; ++i) maps.emplace_back(contexts, rate);
  return maps;
}

}  // namespace silpack
