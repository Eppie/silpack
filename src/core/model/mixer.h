#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <vector>

namespace silpack {

// Blends several predictions into one: a weighted sum of their logits. There are many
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

  /// Bring the weights for a future mix into cache, one 128-byte line at a time.
  void prefetch(std::size_t set) const {
    const float* weights = &weights_[set * inputs_];
    for (std::size_t i = 0; i < inputs_; i += 32) __builtin_prefetch(weights + i);
  }

  /// Returns the blend, as a logit.
  float mix(std::span<const float> inputs, std::size_t set);

  /// Trains the weights that the last mix() used. `inputs` must still be the same.
  void update(std::span<const float> inputs, int bit, float learningRate);

  /// How often the set that the last mix() used has been trained.
  std::uint32_t timesTrained() const { return timesTrained_[set_]; }

 private:
  friend class MixerLayer;

  struct Free {
    void operator()(float* memory) const { std::free(memory); }
  };
  /// The weights of every set, zeros until it is first used.
  static std::unique_ptr<float[], Free> allocate(std::size_t count);

  std::size_t inputs_;
  std::vector<float> initialWeights_;
  std::unique_ptr<float[], Free> weights_;
  std::vector<std::uint8_t> isReady_;  // whether a set has had its initial weights
  std::vector<std::uint32_t> timesTrained_;
  std::size_t set_ = 0;
  float p_ = 0.5f;
};

}  // namespace silpack
