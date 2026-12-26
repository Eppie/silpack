#pragma once

#include <algorithm>
#include <cmath>

namespace xmlpack {

// Predictions are combined as logits: 0 means no idea, large positive means surely 1,
// large negative means surely 0.

inline constexpr float kMaxLogit = 14.0f;

inline float logit(float p) { return std::log(p / (1.0f - p)); }
inline float logistic(float x) { return 1.0f / (1.0f + std::exp(-x)); }

}  // namespace xmlpack
