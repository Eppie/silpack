#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "core/model/neural_net.h"
#include "files/xray/stage.h"

namespace silpack::xray {

// The distribution of errors is skewed in the brightest parts of the image.
// Use a mixture of three normal distributions. Shifts and widths are in units
// of the original spread.
struct Component {
  float weight;
  float shift;
  float width;
};
using Mixture = std::array<Component, 3>;

// Estimates a distribution of errors from the recent pixels.
class Calibration {
 public:
  explicit Calibration(std::size_t width);
  Estimate predict(std::size_t x, std::size_t y, Estimate estimate, float start, float interference);
  void learn(float pixel);
  const Mixture& mixture() const { return mixture_; }

 private:
  static constexpr std::size_t kBatch = 512;
  static constexpr std::size_t kRows = 9;
  struct Previous {
    float pixel = 0;
    float error = 0;
    float spread = 1;
  };
  Mixture mixture_;
  std::size_t width_;
  std::vector<Previous> pixels_;
  Previous* current_ = nullptr;
  Estimate estimate_;
  NeuralNet network_;
  WorkerPool workers_{1};
  NeuralNet::Shard next_;
  NeuralNet::Shard batch_;
  std::size_t count_ = 0;
  std::array<float, kBatch> errors_{};
};

}  // namespace silpack::xray
