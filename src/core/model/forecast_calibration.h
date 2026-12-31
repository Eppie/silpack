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

#include "core/model/logistic.h"

namespace silpack {

// A byte forecast can be confident about the next bit even after the bits already
// read have ruled out its favorite bytes. Learn how much to correct the final
// prediction as the remaining probability mass of each forecast changes.
class ForecastCalibration {
 public:
  explicit ForecastCalibration(std::size_t forecasts)
      : weights_((kShared + kPerForecast * forecasts) * kBins), keys_(kShared + kPerForecast * forecasts) {}

  void begin(float probability, std::size_t prefix, std::size_t known, std::size_t match,
             std::span<const float> inputs, std::span<const float> mixers) {
    original_ = probability;
    sign_ = probability > 0.5f ? 1.0f : -1.0f;
    strength_ = sign_ * logit(probability);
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
    add(confidence_ * 16 + opinion);
    add(a * 16 + opinion);
    add(b * 16 + opinion);
    add(confidence_ * 16 + a);
    add(confidence_ * 16 + b);
    add(confidence_ * 256 + a * 16 + opinion);
  }

  float prediction() const { return logistic(sign_ * std::clamp(strength_ + correction_, -15.0f, 15.0f)); }

  void learn(int bit, float prediction) {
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
  static constexpr std::size_t kBins = 4096;
  static std::size_t bin(float value) { return static_cast<std::size_t>(std::clamp(value, 0.0f, 31.0f)); }
  static std::size_t surprise(float chance) {
    const auto exponent = std::bit_cast<std::uint32_t>(std::clamp(chance, 0.0f, 1.0f)) >> 23;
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
