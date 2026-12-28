#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "core/hash.h"
#include "core/model/float16.h"

namespace silpack::mozilla {

// Learns which kinds of registers or offsets suit different instructions. A field asks for
// certain properties and each candidate offers some. Both are vectors, and their
// dot product contributes to the score.
template <std::size_t count>
class FieldMatch {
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

  using Features = std::array<std::uint64_t, 16>;

  void ask(const Features& facts) {
    request_ = sum(facts, requestIndices_, 0);
    change_ = {};
  }

  /// Different threads can do different candidates.
  float offer(std::size_t r, const Features& facts) {
    offers_[r] = sum(facts, indices_[r], 1);
    return dotProduct(request_.data(), offers_[r].data(), kSize);
  }

  void learn(std::span<const float> chances, std::uint32_t actual) {
    const auto stride = chances.size() / count;
    if (actual % stride != 0) return;
    for (std::size_t r = 0; r < count; ++r) {
      const float error = (r * stride == actual ? 1.0f : 0.0f) - chances[r * stride];
      if (std::abs(error) > 0.0001f) adjust(r, error);
    }
    update(requestIndices_, change_);
    rate_ = 0.0012f + 0.0038f / (1.0f + static_cast<float>(++lessons_) / 500000.0f);
  }

  /// Roughly how many nanoseconds an offer takes.
  static constexpr std::size_t kTime = 120;

 private:
  void adjust(std::size_t r, float error) {
    Vector step;
    for (std::size_t i = 0; i < kSize; ++i) {
      change_[i] += error * offers_[r][i];
      step[i] = error * request_[i];
    }
    update(indices_[r], step);
  }

  static constexpr std::size_t kSize = 24;
  static constexpr int kBits = 16;
  using Vector = std::array<float, kSize>;
  using Indices = std::array<std::uint32_t, 16>;

  Vector sum(const Features& facts, Indices& indices, std::uint32_t kind) {
    Vector value{};
    for (std::size_t i = 0; i < facts.size(); ++i) {
      indices[i] = static_cast<std::uint32_t>(hashOf({facts[i], i, kind}) >> (64 - kBits));
      const Vector& part = weights_[indices[i]];
      for (std::size_t j = 0; j < kSize; ++j) value[j] += part[j];
    }
    return value;
  }

  void update(const Indices& indices, const Vector& step) {
    for (std::uint32_t index : indices) {
      auto& vector = weights_[index];
      for (std::size_t j = 0; j < kSize; ++j)
        vector[j] = std::clamp(vector[j] + rate_ * step[j], -0.8f, 0.8f);
    }
  }

  std::vector<Vector> weights_ = std::vector<Vector>(1u << kBits);
  Indices requestIndices_{};
  Vector request_{};
  Vector change_{};
  std::array<Indices, count> indices_{};
  std::array<Vector, count> offers_{};
  std::uint32_t lessons_ = 0;
  float rate_ = 0.005f;
};

}  // namespace silpack::mozilla
