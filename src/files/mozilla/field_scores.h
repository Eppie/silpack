#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "core/hash.h"
#include "core/model/activation.h"
#include "core/model/float32x4.h"
#include "core/team.h"

namespace silpack::mozilla {

/// How much higher the chance of a candidate should have been.
struct FieldError {
  std::uint32_t candidate;
  float error;
};

// A softmax over possible values of a field, with a score for each
// feature of each candidate. For example, when choosing a register, how recently
// it was written matters even if the instruction itself has never occurred.
//
// Features come in groups, each with weights of its own. So different threads can do different
// groups, and each finds most of its weights where it left them.
template <std::size_t count, std::size_t features>
class FieldScores {
 public:
  static constexpr std::size_t kValues = 256;
  using Features = std::array<std::uint64_t, features>;

  /// Has different threads call describe(i) for each of the first candidates, which has to call
  /// score() for it. `time` is roughly how many nanoseconds it takes, apart from score().
  template <typename Describe>
  void scoreAll(std::size_t candidates, std::size_t time, const Describe& describe) {
    active_ = candidates;
    myTeam().run(active_ * (kTime + time), [&](std::size_t share, std::size_t shares) {
      const Range some = shareOf(active_, share, shares, 4);
      for (std::size_t i = some.begin; i < some.end; ++i) describe(static_cast<std::uint32_t>(i));
    });
    myTeam().run(active_ * kTime,
                 [&](std::size_t share, std::size_t shares) { addWeights(shareOf(kGroups, share, shares)); });
    for (const auto& sums : sums_) {
      for (std::size_t i = 0; i < active_; ++i) scores_[i] += sums[i];
    }
  }

  void score(std::uint32_t candidate, const Features& facts, float value = 0.0f) {
    for (std::size_t i = 0; i < features; ++i) {
      indices_[candidate][i] = static_cast<std::uint32_t>(hashOf({facts[i], i}) >> (64 - kTableBits));
    }
    scores_[candidate] = value;
  }

  /// Call after scoreAll(). Candidate i stands for the value i * stride. For instance a register in the
  /// operand field of an integer instruction has three more bits after it.
  std::span<const float> probabilities(std::size_t stride) {
    stride_ = stride;
    softmaxInPlace(std::span(scores_).first(active_), 30.0f);
    probabilities_.fill(0.0f);
    for (std::size_t i = 0; i < active_; ++i) probabilities_[i * stride_] = scores_[i];
    return std::span(probabilities_).first(count * stride_);
  }

  /// The candidates whose chances were off, now that the value is known.
  std::span<const FieldError> errors(std::uint32_t value) {
    std::size_t found = 0;
    for (std::uint32_t i = 0; i < active_ && value % stride_ == 0; ++i) {
      const float error = (i * stride_ == value ? 1.0f : 0.0f) - probabilities_[i * stride_];
      if (std::abs(error) >= 0.0001f) errors_[found++] = {i, error};
    }
    return std::span(errors_).first(found);
  }

  void learn(std::uint32_t value, float rate) {
    const auto wrong = errors(value);
    myTeam().run(wrong.size() * kTime, [&](std::size_t share, std::size_t shares) {
      learnGroups(wrong, rate, shareOf(kGroups, share, shares));
    });
  }

  /// A part of learn(). Different threads can do different groups.
  void learnGroups(std::span<const FieldError> wrong, float rate, Range groups) {
    for (std::size_t group = groups.begin; group < groups.end; ++group) {
      for (const auto [candidate, error] : wrong) {
        std::array<Weight*, kGroup> weights;
        std::array<float, kGroup> values, squares;
        for (std::size_t i = 0; i < kGroup; ++i) {
          weights[i] = &weightOf(candidate, group, i);
          values[i] = weights[i]->value;
          squares[i] = weights[i]->squares;
        }
        const Float32x4 total =
            (Float32x4::load(squares.data()) + Float32x4::all(error * error)).atMost(Float32x4::all(400.0f));
        const Float32x4 step = Float32x4::all(rate * error) / (Float32x4::all(0.5f) + total).squareRoot();
        (Float32x4::load(values.data()) + step).store(values.data());
        total.store(squares.data());
        for (std::size_t i = 0; i < kGroup; ++i) *weights[i] = {values[i], squares[i]};
      }
    }
  }

  static constexpr std::size_t kGroup = 4;
  static constexpr std::size_t kGroups = (features + kGroup - 1) / kGroup;
  /// Roughly how many nanoseconds each step takes for one candidate.
  static constexpr std::size_t kTime = features * 2;

 private:
  static constexpr int kTableBits = 17;  // for each group

  struct Weight {
    float value = 0;
    float squares = 0;
  };

  Weight& weightOf(std::size_t candidate, std::size_t group, std::size_t i) {
    return weights_[(group << kTableBits) + indices_[candidate][group * kGroup + i]];
  }

  void addWeights(Range groups) {
    // Ask for all the memory first, so that it can arrive at the same time.
    for (std::size_t group = groups.begin; group < groups.end; ++group) {
      for (std::size_t j = 0; j < active_; ++j) {
        for (std::size_t i = 0; i < kGroup; ++i) __builtin_prefetch(&weightOf(j, group, i), 1);
      }
    }
    for (std::size_t group = groups.begin; group < groups.end; ++group) {
      for (std::size_t j = 0; j < active_; ++j) {
        sums_[group][j] = (weightOf(j, group, 0).value + weightOf(j, group, 1).value) +
                          (weightOf(j, group, 2).value + weightOf(j, group, 3).value);
      }
    }
  }

  std::vector<Weight> weights_ = std::vector<Weight>(kGroups << kTableBits);
  // The last group can have places without a feature. All candidates have the same weight there.
  std::array<std::array<std::uint32_t, kGroups * kGroup>, count> indices_{};
  std::array<std::array<float, count>, kGroups> sums_{};
  std::array<float, count> scores_{};
  std::array<float, kValues> probabilities_{};
  std::array<FieldError, count> errors_{};
  std::size_t stride_ = 1;
  std::size_t active_ = count;
};

}  // namespace silpack::mozilla
