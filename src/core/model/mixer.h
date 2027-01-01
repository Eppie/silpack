#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>

#include "core/array.h"
#include "core/memory.h"

namespace silpack {

// A logistic mixer combines predictions by summing weighted log-odds. There are many
// sets of weights, and the caller picks one for each bit. The set in use is trained
// after every bit to favor whichever inputs have been right.
//
// Most sets are never used. A set gets its initial weights when it is first used, so that the
// system never has to provide memory for the others.
class Mixer {
 public:
  /// The number of inputs must be a multiple of this.
  static constexpr std::size_t kLanes = 16;

  Mixer(std::size_t inputs, std::size_t sets, float initialWeight);
  /// With a different initial weight for each input.
  Mixer(std::span<const float> initialWeights, std::size_t sets);
  Mixer(const Mixer& other);
  Mixer(Mixer&&) noexcept = default;
  Mixer& operator=(Mixer other) noexcept;
  ~Mixer() = default;

  /// Bring the weights for a future mix into the cache, one line at a time.
  void prefetch(std::size_t set) const {
    const float* weights = &weights_[set * inputs_];
    for (std::size_t i = 0; i < inputs_; i += kCacheLine / sizeof(float)) __builtin_prefetch(weights + i);
  }

  /// Returns the combined log-odds.
  float mix(std::span<const float> inputs, std::size_t set);

  /// Probability corresponding to the log-odds returned by the last mix().
  float probability() const { return p_; }

  /// Scale for the first layer when large inputs would amplify a shared error.
  static float inputScale(std::span<const float> inputs);

  /// Trains the weights that the last mix() used. `inputs` must still be the same.
  /// With feedback, also learn from the combined prediction of the next layer.
  void update(std::span<const float> inputs, int bit, float learningRate, float feedbackFraction = 0.0f,
              float combined = 0.5f);

  /// How often the set that the last mix() used has been trained.
  std::uint32_t timesTrained() const { return timesTrained_[set_]; }

 private:
  friend class MixerLayer;

  std::size_t inputs_;
  Array<float> initialWeights_;
  ZeroedArray<float> weights_;   // of every set, zeros until it is first used
  Array<std::uint8_t> isReady_;  // whether a set has had its initial weights
  Array<std::uint32_t> timesTrained_;
  std::size_t set_ = 0;
  float p_ = 0.5f;
};

}  // namespace silpack
