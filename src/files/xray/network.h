#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace silpack::xray {

// A small neural network that predicts a number from some inputs. Its output is a weighted sum
// of the inputs and of hidden units, which are themselves weighted sums of the inputs, squeezed
// into the range from -1 to 1. It learns from every example at once, a little at a time.
class Network {
 public:
  /// The number of inputs must be a multiple of 4.
  Network(std::size_t inputs, std::size_t hiddenUnits);

  float predict(const float* inputs);

  /// Makes the output for the inputs of the last predict() larger if `error` is positive, and
  /// smaller if it is negative.
  void learn(const float* inputs, float error, float rate);

 private:
  // How large the changes to a weight tend to be. Each weight changes by about the same amount.
  struct Weights {
    explicit Weights(std::size_t count, float startSquare) : values(count), squares(count, startSquare) {}
    std::vector<float> values;
    std::vector<float> squares;
  };

  static void change(Weights& weights, std::size_t first, std::span<const float> gradient, float factor,
                     float rate, float floor);

  std::size_t inputs_;
  std::size_t hidden_;
  Weights direct_;    // from each input to the output
  Weights toHidden_;  // from each input to each hidden unit
  Weights toOutput_;  // from each hidden unit to the output
  std::vector<float> units_;
  std::vector<float> slopes_;  // how much each unit reacts to its sum
};

}  // namespace silpack::xray
