#include "files/xray/network.h"

#include <cmath>

#include "core/lcg32.h"
#include "core/model/float32x16.h"
#include "files/xray/normal_equations.h"

namespace silpack::xray {
namespace {

constexpr float kKept = 0.9995f;
constexpr float kStartRange = 0.1f;

}  // namespace

Network::Network(std::size_t inputs, std::size_t hiddenUnits)
    : inputs_(inputs),
      hidden_(hiddenUnits),
      direct_(inputs, 1e-3f),
      toHidden_(inputs * hiddenUnits, 1e-4f),
      toOutput_(hiddenUnits, 1e-3f),
      units_(hiddenUnits),
      slopes_(hiddenUnits) {
  // The hidden units must start out different from each other, or they would stay the same.
  std::uint32_t random = 12345;
  for (float& weight : toHidden_.values) {
    random = nextLcg32(random);
    weight = (static_cast<float>(random >> 16) / 32768.0f - 1.0f) * kStartRange;
  }
}

float Network::predict(const float* inputs) {
  float output = dotProduct(direct_.values.data(), inputs, inputs_);
  for (std::size_t i = 0; i < hidden_; ++i) {
    const float sum = dotProduct(&toHidden_.values[i * inputs_], inputs, inputs_);
    const float scale = 1.0f / (1.0f + std::abs(sum));
    units_[i] = sum * scale;
    slopes_[i] = scale * scale;
    output += toOutput_.values[i] * units_[i];
  }
  return output;
}

void Network::learn(const float* inputs, float error, float rate) {
  const std::span<const float> all(inputs, inputs_);
  change(direct_, 0, all, error, rate, 1e-4f);
  for (std::size_t i = 0; i < hidden_; ++i) {
    change(toHidden_, i * inputs_, all, error * toOutput_.values[i] * slopes_[i], rate, 1e-6f);
  }
  change(toOutput_, 0, units_, error, rate, 1e-4f);
}

void Network::change(Weights& weights, std::size_t first, std::span<const float> gradient, float factor,
                     float rate, float floor) {
  float* const values = &weights.values[first];
  float* const squares = &weights.squares[first];
  for (std::size_t i = 0; i < gradient.size(); ++i) {
    const float step = factor * gradient[i];
    squares[i] = squares[i] * kKept + (1.0f - kKept) * step * step;
    values[i] += rate * step / std::sqrt(squares[i] + floor);
  }
}

}  // namespace silpack::xray
