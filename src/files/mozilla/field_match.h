#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "core/hash.h"
#include "core/model/float16.h"
#include "core/team.h"
#include "files/mozilla/field_scores.h"

namespace silpack::mozilla {

// Learns which kinds of registers or offsets suit different instructions. A field asks for
// certain properties and each candidate offers some. Both are vectors, and their
// dot product contributes to the score.
template <std::size_t count>
class FieldMatch {
 private:
  static constexpr std::size_t kFacts = 16;

 public:
  FieldMatch() {
    std::uint32_t seed = 42;
    for (auto& vector : weights_) {
      for (float& x : vector) {
        seed = seed * 1664525 + 1013904223;
        x = (static_cast<float>(seed >> 8) / 8388608.0f - 1.0f) * 0.05f;
      }
    }
  }

  using Features = std::array<std::uint64_t, kFacts>;

  void ask(const Features& facts) { request_ = sum(facts, requestIndices_, 0); }

  /// Different threads can do different candidates.
  float offer(std::size_t r, const Features& facts) {
    offers_[r] = sum(facts, indices_[r], 1);
    return dotProduct(request_.data(), offers_[r].data(), kSize);
  }

  /// Together with the scores that it contributed to.
  template <std::size_t features>
  void learnWith(FieldScores<count, features>& scores, std::uint32_t actual, float rate) {
    const auto wrong = scores.errors(actual);
    if (wrong.empty()) return;
    Vector change{};
    for (const auto [candidate, error] : wrong) {
      for (std::size_t i = 0; i < kSize; ++i) change[i] += error * offers_[candidate][i];
    }
    myTeam().run(wrong.size() * (scores.kTime + kLearnTime), [&](std::size_t share, std::size_t shares) {
      scores.learnGroups(wrong, rate, shareOf(scores.kGroups, share, shares));
      learnFacts(wrong, change, shareOf(kFacts, share, shares, kGroup));
    });
    rate_ = 0.0012f + 0.0038f / (1.0f + static_cast<float>(++lessons_) / 500000.0f);
  }

  /// Roughly how many nanoseconds an offer takes, and learning from one.
  static constexpr std::size_t kTime = 120;
  static constexpr std::size_t kLearnTime = 60;

 private:
  static constexpr std::size_t kSize = 2 * Float16::kSize;
  // The facts come in groups with weights of their own, which different threads can change.
  static constexpr std::size_t kGroup = 4;
  static constexpr int kBits = 14;  // for each group
  struct alignas(64) Vector : std::array<float, kSize> {};
  using Indices = std::array<std::uint32_t, kFacts>;

  Vector sum(const Features& facts, Indices& indices, std::uint32_t kind) {
    Vector value{};
    for (std::size_t i = 0; i < facts.size(); ++i) {
      indices[i] =
          static_cast<std::uint32_t>((i / kGroup) << kBits | hashOf({facts[i], i, kind}) >> (64 - kBits));
      const Vector& part = weights_[indices[i]];
      for (std::size_t j = 0; j < kSize; ++j) value[j] += part[j];
    }
    return value;
  }

  void learnFacts(std::span<const FieldError> wrong, const Vector& change, Range facts) {
    for (const auto [candidate, error] : wrong) {
      Vector step;
      for (std::size_t i = 0; i < kSize; ++i) step[i] = error * request_[i];
      update(indices_[candidate], step, facts);
    }
    update(requestIndices_, change, facts);
  }

  void update(const Indices& indices, const Vector& step, Range facts) {
    for (std::size_t i = facts.begin; i < facts.end; ++i) {
      Vector& vector = weights_[indices[i]];
      for (std::size_t j = 0; j < kSize; ++j)
        vector[j] = std::clamp(vector[j] + rate_ * step[j], -0.8f, 0.8f);
    }
  }

  std::vector<Vector> weights_ = std::vector<Vector>((kFacts / kGroup) << kBits);
  Indices requestIndices_{};
  Vector request_{};
  std::array<Indices, count> indices_{};
  std::array<Vector, count> offers_{};
  std::uint32_t lessons_ = 0;
  float rate_ = 0.005f;
};

}  // namespace silpack::mozilla
