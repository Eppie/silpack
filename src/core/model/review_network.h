#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/model/sequence_network.h"

namespace silpack {

// Revisit short passages from the decoded prefix between training windows.
// Keep their recurrent state apart from that of the current passage so only
// the learned weights carry over. The full input of one step is a few tokens.
template <std::size_t N>
class ReviewNetwork {
 public:
  ReviewNetwork(SequenceNetwork::Options options, unsigned repeats, std::size_t limit = SIZE_MAX)
      : network_(options),
        output_(network_.addOutput(256)),
        window_(options.horizon),
        repeats_(repeats),
        limit_(limit) {
    chances_ = network_.forecast(output_);
  }

  SequenceNetwork& network() { return network_; }

  /// Continue from a network with the same options. Copy its review history
  /// and point the forecast into our own copy of the output layer.
  void continueFrom(ReviewNetwork& other) {
    network_.continueFrom(other.network_);
    chances_ = network_.lastForecast();
    limit_ = other.limit_;
    random_ = other.random_;
    examples_ = other.examples_;
    reviewState_ = other.reviewState_;
  }

  void learn(std::uint8_t byte) {
    if (!examples_.empty()) examples_.back().target = byte;
    network_.learn(byte);
  }

  void advance(std::span<const std::uint32_t> tokens) {
    static_assert(N <= 255);
    assert(tokens.size() <= N);
    if (!examples_.empty() && examples_.size() % window_ == 0) review();
    if (examples_.size() >= limit_) {
      // Once the network has had enough examples, stay with the current
      // passage. Revisiting other stories competes with the local vocabulary.
      examples_.clear();
      limit_ = 0;
    } else {
      Example& example = examples_.emplace_back();
      example.count = static_cast<std::uint8_t>(tokens.size());
      std::copy(tokens.begin(), tokens.end(), example.input.begin());
    }
    network_.advance(tokens);
    chances_ = network_.forecast(output_);
  }

  std::span<const float> chances() const { return chances_; }
  // Additional choices at this step are trained on the first visit only.
  std::span<const float> forecastAmong(std::span<const std::uint32_t> items) {
    return network_.forecastAmong(items);
  }
  void learnAmong(std::size_t item) { network_.learnAmong(item); }

 private:
  struct Example {
    std::array<std::uint32_t, N> input;
    std::uint8_t count;
    std::uint8_t target;
  };
  void review() {
    network_.exchangeState(reviewState_);
    for (unsigned pass = 0; pass < repeats_; ++pass) {
      random_ = random_ * 1664525u + 1013904223u;
      const auto positions = examples_.size() - window_ + 1;
      const std::size_t start = (static_cast<std::uint64_t>(random_) * positions) >> 32;
      for (const Example& e : std::span(examples_).subspan(start, window_)) {
        network_.advance(std::span(e.input).first(e.count));
        network_.forecast(output_);
        network_.learn(e.target);
      }
    }
    network_.exchangeState(reviewState_);
  }

  SequenceNetwork network_;
  std::size_t output_;
  std::size_t window_;
  unsigned repeats_;
  std::size_t limit_;
  std::span<const float> chances_;
  std::uint32_t random_ = 193002;
  std::vector<Example> examples_;
  AlignedVector<float> reviewState_;
};

}  // namespace silpack
