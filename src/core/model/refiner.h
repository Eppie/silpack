#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

#include "core/memory.h"
#include "core/model/logistic.h"

namespace silpack {

// Corrects a finished prediction using what really happened the other times it was made
// in the same situation. Each situation has a curve from predicted to actual
// probability, stored as points that are interpolated.
class Refiner {
 public:
  static constexpr float kDefaultRate = 0.02f;

  explicit Refiner(std::size_t situations, float rate = kDefaultRate) : rate_(rate), curves_(situations) {
    for (Curve& curve : curves_) {
      for (std::size_t i = 0; i < kPoints; ++i) {
        curve[i] = logistic((static_cast<float>(i) - kCenter) * kSpacing);
      }
    }
  }

  /// Asks for the memory that refine() is going to need.
  void prefetch(std::size_t situation) const {
    const auto* const curve = reinterpret_cast<const char*>(&curves_[situation]);
    for (std::size_t i = 0; i < sizeof(Curve); i += kCacheLine) __builtin_prefetch(curve + i, 1);
  }

  /// Returns the corrected probability of a 1.
  float refine(float predictedLogit, std::size_t situation) {
    const float x = std::clamp(predictedLogit / kSpacing + kCenter, 0.0f, 2 * kCenter - 0.001f);
    const auto below = static_cast<std::size_t>(x);
    fraction_ = x - static_cast<float>(below);
    situation_ = situation;
    below_ = below;
    const auto* point = &curves_[situation][below];
    return point[0] * (1.0f - fraction_) + point[1] * fraction_;
  }

  /// Trains the points that the last refine() used.
  void update(int bit) {
    auto* point = &curves_[situation_][below_];
    const float target = static_cast<float>(bit);
    point[0] += (target - point[0]) * rate_ * (1.0f - fraction_);
    point[1] += (target - point[1]) * rate_ * fraction_;
  }

  /// Becomes a copy of a refiner of the same size.
  void continueFrom(const Refiner& other) { *this = other; }

 private:
  static constexpr std::size_t kPoints = 33;
  static constexpr float kCenter = 16.0f;
  static constexpr float kSpacing = 0.75f;

  using Curve = std::array<float, kPoints>;
  float rate_;
  AlignedVector<Curve> curves_;
  // Keep the pending update relative to its curve when copying a trained model.
  std::size_t situation_ = 0;
  std::size_t below_ = 0;
  float fraction_ = 0.0f;
};

}  // namespace silpack
