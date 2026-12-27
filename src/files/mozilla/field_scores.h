#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "core/hash.h"
#include "core/model/logistic.h"

namespace silpack::mozilla {

// A softmax over possible values of a field, with a score for each
// feature of each candidate. For example, when choosing a register, how recently
// it was written matters even if the instruction itself has never occurred.
template <std::size_t count, std::size_t features>
class FieldScores {
 public:
  static constexpr std::size_t kValues = 256;
  using Features = std::array<std::uint64_t, features>;

  void score(std::uint32_t candidate, const Features& facts, float value = 0.0f) {
    for (std::size_t i = 0; i < features; ++i) {
      const auto index = static_cast<std::uint32_t>(hashOf({facts[i], i}) >> (64 - kTableBits));
      indices_[candidate][i] = index;
      __builtin_prefetch(&weights_[index], 1);
    }
    initial_[candidate] = value;
  }

  /// Candidate i stands for the value i * stride. For instance a register in the
  /// operand field of an integer instruction has three more bits after it.
  std::span<const float> probabilities(std::size_t stride, std::size_t candidates = count) {
    active_ = candidates;
    stride_ = stride;
    // Gather indices for all candidates before reading the weights. Four
    // independent sums can advance together without changing the order
    // in which each individual score is accumulated.
    std::array<float, count> scores = initial_;
    std::size_t candidate = 0;
    for (; candidate + 4 <= active_; candidate += 4) {
      const auto* entries = &indices_[candidate];
      float a = scores[candidate], b = scores[candidate + 1];
      float c = scores[candidate + 2], d = scores[candidate + 3];
      for (std::size_t i = 0; i < features; ++i) {
        a += weights_[entries[0][i]].value;
        b += weights_[entries[1][i]].value;
        c += weights_[entries[2][i]].value;
        d += weights_[entries[3][i]].value;
      }
      scores[candidate] = a;
      scores[candidate + 1] = b;
      scores[candidate + 2] = c;
      scores[candidate + 3] = d;
    }
    for (; candidate < active_; ++candidate) {
      for (auto index : indices_[candidate]) scores[candidate] += weights_[index].value;
    }
    chances_.fill(0.0f);
    const float maximum =
        *std::max_element(scores.begin(), scores.begin() + static_cast<std::ptrdiff_t>(active_));
    float sum = 0;
    for (std::size_t i = 0; i < active_; ++i) {
      float& p = chances_[i * stride_];
      p = exponential(std::max(scores[i] - maximum, -30.0f));
      sum += p;
    }
    for (std::size_t i = 0; i < active_; ++i) chances_[i * stride_] /= sum;
    return std::span(chances_).first(count * stride_);
  }

  void learn(std::uint32_t value, float rate = 0.1f) {
    if (value % stride_ != 0) return;
    for (std::size_t i = 0; i < active_; ++i) {
      const float error = (i * stride_ == value ? 1.0f : 0.0f) - chances_[i * stride_];
      if (std::abs(error) < 0.0001f) continue;
      for (const std::uint32_t index : indices_[i]) {
        Weight& weight = weights_[index];
        weight.squares = std::min(400.0f, weight.squares + error * error);
        weight.value += rate * error / std::sqrt(0.5f + weight.squares);
      }
    }
  }

 private:
  static constexpr int kTableBits = 21;

  struct Weight {
    float value = 0;
    float squares = 0;
  };

  std::vector<Weight> weights_{1u << kTableBits};
  std::array<std::array<std::uint32_t, features>, count> indices_{};
  std::array<float, count> initial_{};
  std::array<float, kValues> chances_{};
  std::size_t stride_ = 1;
  std::size_t active_ = count;
};

}  // namespace silpack::mozilla
