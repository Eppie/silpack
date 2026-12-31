#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/model/stretch_squash.h"

namespace silpack {

// A byte forecast can be confident about the next bit even after the bits already
// read have ruled out its favorite bytes. Learn how much to correct the final
// prediction as the remaining probability mass of each forecast changes.
class ForecastCalibration {
 public:
  explicit ForecastCalibration(std::size_t forecasts)
      : weights_((kShared + kPerForecast * forecasts) * kBins), keys_(kShared + kPerForecast * forecasts) {}

  void begin(float probability, std::size_t prefix, std::size_t known, std::size_t match,
             std::span<const float> inputs, std::span<const float> mixers, std::size_t role = 0,
             std::size_t last = 0) {
    role_ = role;
    if (role_) {
      prefix_ = prefix;
      last_ = last;
      if (opinions_.empty()) opinions_.resize((keys_.size() - kShared) / kPerForecast);
    }
    original_ = probability;
    sign_ = probability > 0.5f ? 1.0f : -1.0f;
    strength_ = sign_ * stretch(probability);
    const auto level = static_cast<std::size_t>(std::min(31.0f, strength_ * 2));
    confidence_ = level / 3;
    if (prefix == 1) {
      previous_ = mass_;
      mass_ = 1;
    }
    used_ = 0;
    correction_ = 0;
    add(level);
    add(confidence_ * 256 + prefix, sign_);
    add(confidence_ * 32 + known);
    add(confidence_ * 64 + match);
    add(confidence_ * 16 + surprise(mass_));
    add(confidence_ * 16 + surprise(previous_));
    const Stats contexts(inputs, 4);
    const Stats first(mixers, 1);
    add(confidence_ * 32 + std::min<std::size_t>(31, contexts.count / 3));
    add(confidence_ * 32 + first.spread());
    add(confidence_ * 32 + contexts.spread());
    add(confidence_ * 32 + bin(12 + sign_ * contexts.mean * 4));
    add(confidence_ * 32 + bin(12 + (sign_ * first.mean - strength_) * 3));
  }

  void consider(float logOdds, float mass, float highest) {
    const auto a = surprise(mass), b = surprise(highest);
    const auto opinion = static_cast<std::size_t>(std::clamp(8 + sign_ * logOdds, 0.0f, 15.0f));
    if (role_) opinions_[(used_ - kShared) / kPerForecast] = {logOdds, a};
    add(confidence_ * 16 + opinion);
    add(a * 16 + opinion);
    add(b * 16 + opinion);
    add(confidence_ * 16 + a);
    add(confidence_ * 16 + b);
    add(confidence_ * 256 + a * 16 + opinion);
  }

  float prediction() {
    const auto odds = sign_ * std::clamp(strength_ + correction_, -15.0f, 15.0f);
    const float base = squash(odds);
    if (!role_) return base;
    beforeRole_ = base;
    return applyRoleCorrection(odds);
  }

  void learn(int bit, float prediction) {
    if (role_) {
      for (std::size_t j = 0; j < active_; ++j) {
        const auto [key, factor] = terms_[j];
        auto& w = extra_[key];
        const auto difference = factor * (static_cast<float>(bit) - prediction);
        w.square += difference * difference;
        w.value += 0.015f * difference / std::sqrt(4 + w.square);
      }
      prediction = beforeRole_;
    }
    const float error = (static_cast<float>(bit) - prediction) * sign_;
    mass_ *= bit ? original_ : 1 - original_;
    for (std::size_t i = 0; i < used_; ++i) {
      auto& w = weights_[keys_[i]];
      w.square += error * error;
      // The prefix also learns a bias toward a particular side, regardless of the favorite.
      w.value += 0.02f * error * (i == 1 ? sign_ : 1.0f) / std::sqrt(4 + w.square);
    }
  }

 private:
  static constexpr std::size_t kShared = 11;
  static constexpr std::size_t kPerForecast = 6;
  // Otherwise the stride between contexts is an exact multiple of 16 KiB.
  // Offset neighboring rows by a cache line to spread simultaneous lookups.
  static constexpr std::size_t kPadding = 16;
  static constexpr std::size_t kBins = 4096 + kPadding;
  static std::size_t bin(float value) { return static_cast<std::size_t>(std::clamp(value, 0.0f, 31.0f)); }
  static std::size_t surprise(float probability) {
    const auto exponent = std::bit_cast<std::uint32_t>(std::clamp(probability, 0.0f, 1.0f)) >> 23;
    return std::min(15u, 127u - exponent);
  }

  struct Stats {
    explicit Stats(std::span<const float> values, std::size_t stride) {
      for (std::size_t i = 0; i < values.size(); i += stride) {
        const float x = values[i];
        count += x != 0;
        mean += x;
        square += x * x;
      }
      const float n = static_cast<float>(std::max<std::size_t>(count, 1));
      mean /= n;
      square /= n;
    }
    std::size_t spread() const { return bin(std::sqrt(std::max(0.0f, square - mean * mean)) * 3); }
    std::size_t count = 0;
    float mean = 0, square = 0;
  };
  struct Weight {
    float value = 0, square = 0;
  };
  // Different forecasts help choose a word, spell it and select its number.
  // Measure how useful each disagreement with the original prediction has
  // been in the current role. Train the underlying calibration independently.
  float applyRoleCorrection(float odds) {
    constexpr std::size_t width = 8 * 256 + kPadding;
    if (terms_.empty()) {
      terms_.resize(3 + 5 * opinions_.size());
      extra_.resize(terms_.size() * width);
    }
    active_ = 0;
    float result = odds;
    const auto term = [&](std::size_t index, float factor) {
      assert(index < width);
      const auto key = active_ * width + index;
      terms_[active_++] = {key, factor};
      result += extra_[key].value * factor;
    };
    const auto role = (role_ - 1) & 7;
    const auto bit = static_cast<std::size_t>(std::bit_width(prefix_) - 1);
    const auto strength = std::min<std::size_t>(10, static_cast<std::size_t>(std::abs(odds) * 1.5f));
    term(role * 256 + prefix_, 1);
    term(role * 16 + bit, std::clamp(odds, -3.f, 3.f));
    term(role * 32 + strength, odds > 0 ? 1.f : -1.f);
    for (const auto& [opinion, level] : opinions_) {
      const float difference = std::clamp(opinion - odds, -3.f, 3.f);
      term(role * 8 + bit, difference);
      term(role * 16 + strength, difference);
      term(role * 16 + level, difference);
      term(last_, difference);
      term(role * 256 + prefix_, difference);
    }
    return squash(std::clamp(result, -15.f, 15.f));
  }
  struct Opinion {
    float odds;
    std::size_t level;
  };
  struct Term {
    std::size_t index;
    float factor;
  };
  std::vector<Opinion> opinions_;
  std::vector<Weight> extra_;
  std::vector<Term> terms_;
  std::size_t role_ = 0, prefix_ = 0, last_ = 0, active_ = 0;
  float beforeRole_ = 0;
  void add(std::size_t index, float scale = 1.0f) {
    assert(index < kBins && used_ < keys_.size());
    const auto key = used_ * kBins + index;
    keys_[used_++] = key;
    correction_ += scale * weights_[key].value;
  }

  std::vector<Weight> weights_;
  std::vector<std::size_t> keys_;
  std::size_t used_ = 0, confidence_ = 0;
  float mass_ = 1, previous_ = 1;
  float original_ = 0.5f, sign_ = 1, strength_ = 0, correction_ = 0;
};
}  // namespace silpack
