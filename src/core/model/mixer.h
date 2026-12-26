#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace silpack {

// Blends several predictions into one: a weighted sum of their logits. There are many
// sets of weights, and the caller picks one for each bit. The set in use is trained
// after every bit to favor whichever inputs have been right.
class Mixer {
 public:
  /// The number of inputs must be a multiple of this.
  static constexpr std::size_t kLanes = 16;

  Mixer(std::size_t inputs, std::size_t sets, float initialWeight);
  /// With a different initial weight for each input.
  Mixer(std::span<const float> initialWeights, std::size_t sets);

  /// Returns the blend, as a logit.
  float mix(std::span<const float> inputs, std::size_t set);

  /// Trains the weights that the last mix() used. `inputs` must still be the same.
  void update(std::span<const float> inputs, int bit, float learningRate);

  /// How often the set that the last mix() used has been trained.
  std::uint32_t timesTrained() const { return timesTrained_[set_]; }

 private:
  std::size_t inputs_;
  std::vector<float> weights_;
  std::vector<std::uint32_t> timesTrained_;
  std::size_t set_ = 0;
  float p_ = 0.5f;
};

}  // namespace silpack
