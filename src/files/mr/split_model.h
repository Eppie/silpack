#pragma once

#include <array>
#include <cstddef>
#include <span>

#include "core/array.h"
#include "core/coding/bit_predictor.h"
#include "core/model/adaptive_probability_map.h"
#include "core/model/mixer.h"

namespace silpack::mr {

// Predicts one yes or no answer: whether a pixel is above some split. It weighs the opinions of
// all predictors by how good they have been in similar situations.
class SplitModel {
 public:
  /// How many different values each aspect of a situation can have.
  static constexpr std::size_t kNodes = 64;
  static constexpr std::size_t kErrorLevels = 24;
  static constexpr std::size_t kBrightnessLevels = 32;
  struct Situation {
    std::size_t node = 1;        // which split this is, counting from the top of the tree
    std::size_t errorLevel = 0;  // how far off predictions have been nearby
    std::size_t brightness = 0;
  };

  explicit SplitModel(std::size_t opinions);

  /// The caller fills in the log-odds for each split prediction.
  std::span<float> opinions() { return std::span(inputs_).first(opinions_); }
  void begin(const Situation& situation);

  // The interface that SymbolCoder expects.
  int bits() const { return 1; }
  BitProbability32 p1() const {
    return static_cast<BitProbability32>(static_cast<double>(p_) * 4294967296.0);
  }
  void update(int bit);

 private:
  std::size_t opinions_;
  Array<float> inputs_;
  std::array<Mixer, 3> mixers_;  // by node; by node and error level; by node and brightness
  std::array<float, Mixer::kLanes> results_{};
  Mixer lastMixer_;
  AdaptiveProbabilityMap apm_;
  float p_ = 0.5f;
};

}  // namespace silpack::mr
