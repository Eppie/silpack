#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/lcg32.h"
#include "core/model/gru_predictor.h"

namespace silpack {

// Revisit short passages from the decoded prefix between training windows.
// Keep their recurrent state apart from that of the current passage so only
// the learned weights carry over. The full input of one step is a few tokens.
template <std::size_t N>
class ReplayNetwork {
 public:
  ReplayNetwork(GruPredictor::Options options, unsigned replayPasses, std::size_t replayLimit = SIZE_MAX)
      : network_(options),
        outputHead_(network_.addOutputHead(256)),
        bpttWindow_(options.bpttWindow),
        replayPasses_(replayPasses),
        replayLimit_(replayLimit) {
    probabilities_ = network_.forecast(outputHead_);
  }

  GruPredictor& network() { return network_; }

  /// Continue from a network with the same options. Copy its replay history
  /// and point the forecast into our own copy of the output layer.
  void continueFrom(ReplayNetwork& other) {
    network_.continueFrom(other.network_);
    probabilities_ = network_.lastForecast();
    replayLimit_ = other.replayLimit_;
    random_ = other.random_;
    examples_ = other.examples_;
    replayState_ = other.replayState_;
  }

  void learn(std::uint8_t byte) {
    if (!examples_.empty()) examples_.back().target = byte;
    network_.learn(byte);
  }

  void advance(std::span<const std::uint32_t> tokens) {
    static_assert(N <= 255);
    assert(tokens.size() <= N);
    if (!examples_.empty() && examples_.size() % bpttWindow_ == 0) replayWindow();
    if (examples_.size() >= replayLimit_) {
      // Once the network has had enough examples, stay with the current
      // passage. Revisiting other stories competes with the local vocabulary.
      examples_.clear();
      replayLimit_ = 0;
    } else {
      Example& example = examples_.emplace_back();
      example.count = static_cast<std::uint8_t>(tokens.size());
      std::copy(tokens.begin(), tokens.end(), example.input.begin());
    }
    network_.advance(tokens);
    probabilities_ = network_.forecast(outputHead_);
  }

  std::span<const float> probabilities() const { return probabilities_; }
  // Additional choices at this step are trained on the first visit only.
  std::span<const float> predictCandidates(std::span<const std::uint32_t> items) {
    return network_.predictCandidates(items);
  }
  void updateCandidates(std::size_t chosenIndex) { network_.updateCandidates(chosenIndex); }

 private:
  struct Example {
    std::array<std::uint32_t, N> input;
    std::uint8_t count;
    std::uint8_t target;
  };
  void replayWindow() {
    network_.swapHiddenState(replayState_);
    for (unsigned pass = 0; pass < replayPasses_; ++pass) {
      random_ = nextLcg32(random_);
      const auto positions = examples_.size() - bpttWindow_ + 1;
      const std::size_t start = (static_cast<std::uint64_t>(random_) * positions) >> 32;
      for (const Example& e : std::span(examples_).subspan(start, bpttWindow_)) {
        network_.advance(std::span(e.input).first(e.count));
        network_.forecast(outputHead_);
        network_.learn(e.target);
      }
    }
    network_.swapHiddenState(replayState_);
  }

  GruPredictor network_;
  std::size_t outputHead_;
  std::size_t bpttWindow_;
  unsigned replayPasses_;
  std::size_t replayLimit_;
  std::span<const float> probabilities_;
  std::uint32_t random_ = 193002;
  std::vector<Example> examples_;
  AlignedVector<float> replayState_;
};

}  // namespace silpack
