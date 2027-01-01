#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>

#include "core/array.h"
#include "core/coding/bit_predictor.h"
#include "core/model/adagrad.h"
#include "core/model/stretch_squash.h"

namespace silpack::text {

// Each active feature contributes a scaled weight to the base log-odds.
// The caller chooses the features and hashes them to slots in this table.
template <unsigned MaxTerms>
class SparseBitCorrection {
 public:
  explicit SparseBitCorrection(unsigned slots) : weights_(slots) {}

  void copyWeightsFrom(const SparseBitCorrection& other) { weights_ = other.weights_; }

  // On a skipped bit the caller uses the base probability and still calls learn.
  bool begin(BitProbability32 base, bool enabled = true) {
    active_ = 0;
    if (!enabled) return false;
    const float p = static_cast<float>(static_cast<double>(base) / 4294967296.);
    if (p <= .0005f || p >= .9995f) return false;
    logOdds_ = stretch(p);
    adjustment_ = 0;
    return true;
  }

  float sign() const { return logOdds_ > 0 ? 1.f : -1.f; }
  unsigned confidence() const { return std::min(7u, static_cast<unsigned>(std::abs(logOdds_))); }

  [[gnu::always_inline]] void add(unsigned slot, float scale) {
    assert(slot < weights_.size() && active_ < MaxTerms);
    terms_[active_++] = {slot, scale};
    adjustment_ += weights_[slot].value * scale;
  }

  BitProbability32 predict() {
    prediction_ = squash(std::clamp(logOdds_ + adjustment_, -15.f, 15.f));
    return static_cast<BitProbability32>(static_cast<double>(prediction_) * 4294967296.);
  }

  void learn(int bit, float learningRate) {
    // Colliding features update the same accumulator in insertion order.
    for (unsigned i = 0; i < active_; ++i) {
      const auto [slot, scale] = terms_[i];
      weights_[slot].update(scale * (static_cast<float>(bit) - prediction_), learningRate);
    }
  }

 private:
  struct Term {
    unsigned slot;
    float scale;
  };
  Array<AdaGradWeight<>> weights_;
  std::array<Term, MaxTerms> terms_{};
  unsigned active_ = 0;
  float logOdds_ = 0, adjustment_ = 0, prediction_ = 0;
};

}  // namespace silpack::text
