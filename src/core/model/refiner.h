#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

#include "core/model/logistic.h"

namespace silpack {

// Corrects a finished prediction using what really happened the other times it was made
// in the same situation. Each situation has a curve from predicted to actual
// probability, stored as points that are interpolated.
class Refiner {
 public:
  explicit Refiner(std::size_t situations) : curves_(situations) {
    for (Curve& curve : curves_) {
      for (std::size_t i = 0; i < kPoints; ++i) {
        curve[i] = logistic((static_cast<float>(i) - kCenter) * kSpacing);
      }
    }
  }

  /// Returns the corrected probability of a 1.
  float refine(float predictedLogit, std::size_t situation) {
    const float x = std::clamp(predictedLogit / kSpacing + kCenter, 0.0f, 2 * kCenter - 0.001f);
    const auto below = static_cast<std::size_t>(x);
    fraction_ = x - static_cast<float>(below);
    point_ = &curves_[situation][below];
    return point_[0] * (1.0f - fraction_) + point_[1] * fraction_;
  }

  /// Trains the points that the last refine() used.
  void update(int bit) {
    const float target = static_cast<float>(bit);
    point_[0] += (target - point_[0]) * kRate * (1.0f - fraction_);
    point_[1] += (target - point_[1]) * kRate * fraction_;
  }

 private:
  static constexpr std::size_t kPoints = 33;
  static constexpr float kCenter = 16.0f;
  static constexpr float kSpacing = 0.75f;
  static constexpr float kRate = 0.02f;

  using Curve = std::array<float, kPoints>;
  std::vector<Curve> curves_;
  float* point_ = nullptr;
  float fraction_ = 0.0f;
};

}  // namespace silpack
