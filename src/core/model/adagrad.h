#pragma once

#include <cmath>

namespace silpack {

// Scalar AdaGrad for online prediction. A positive direction increases the weight.
// The initial squared-gradient sum controls how fast a new weight learns.
template <unsigned InitialSum = 1>
struct AdaGradWeight {
  static_assert(InitialSum > 0);
  float value = 0;
  float square = static_cast<float>(InitialSum);

  void update(float direction, float learningRate) {
    square += direction * direction;
    value += learningRate * direction / std::sqrt(square);
  }
};

}  // namespace silpack
