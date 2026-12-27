#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "core/model/neural_net.h"
#include "files/xray/stage.h"

namespace silpack::xray {

// Learns when the prediction is biased and when it is too confident, in one network.
// All distances in its inputs and outputs are in units of the expected error.
class Calibration {
 public:
  explicit Calibration(std::size_t width);
  Estimate predict(std::size_t x, std::size_t y, Estimate estimate, float start, float interference);
  void learn(float pixel);

 private:
  static constexpr std::size_t kBatch = 512;
  static constexpr std::size_t kRows = 9;
  struct Previous {
    float pixel = 0;
    float error = 0;
    float spread = 1;
  };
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
