#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>

#include "core/array.h"
#include "core/model/dense_network.h"
#include "core/symbols/cdf_symbol_model.h"
#include "files/sao/star.h"

namespace silpack::sao {

// A distribution of proper motions, conditioned on position, spectrum and magnitude.
// Different groups of stars can stream in different directions and at different speeds.
// Each group has a mean and a spread for each coordinate, and a slope describing how
// motion in one direction affects the expected motion in the other.
class ProperMotionModel {
 public:
  static constexpr int kBits = 14;
  static constexpr std::size_t kKinds = 8;
  static constexpr std::size_t kSurprises = 12;

  /// Motions as numbers below 2^kBits, in increasing order. Minus zero comes before zero.
  static std::uint32_t toCode(SignedNumber motion);
  static SignedNumber fromCode(std::uint32_t code);

  ProperMotionModel(std::uint32_t seed, float rate);

  /// The position, spectrum and magnitude are known. Code right ascension first.
  void begin(const Star& star, const Star* companion);
  std::size_t kind() const { return kind_; }
  std::size_t surprise() const { return surprise_; }
  const DiscreteDistribution* distribution() const { return &prediction_; }
  void learn(Coordinate coordinate, SignedNumber motion);

 private:
  static constexpr std::size_t kGroups = 8;
  static constexpr std::size_t kInputs = 64;
  static constexpr std::size_t kBatch = 128;
  static constexpr std::size_t kHistory = 131072;

  struct Case {
    std::array<float, kInputs> inputs{};
    float across = 0.0f;
    float down = 0.0f;
  };

  // The two precisions are reciprocals of the logistic scales.
  struct Group {
    float weight;
    float across;
    float down;
    float precisionAcross;
    float precisionDown;
    float slope;
  };
  using Groups = std::array<Group, kGroups>;

  struct Distribution final : public DiscreteDistribution {
    float probabilityBelow(std::int32_t code) const override;
    double unit;
    double steps;
    // One optional component for the measured motion of a nearby star.
    std::size_t count = kGroups;
    std::array<double, kGroups + 1> weight;
    std::array<double, kGroups + 1> center;
    std::array<double, kGroups + 1> precision;
  };

  static Groups interpret(std::span<const float> output);
  void study();

  float rate_;
  DenseNetwork network_;
  WorkerPool workers_{1};
  DenseNetwork::BatchShard next_;
  DenseNetwork::BatchShard batch_;
  std::mt19937 generator_;
  Array<Case> history_;
  std::size_t count_ = 0;
  std::size_t kind_ = 0;
  std::size_t surprise_ = 0;
  std::array<Group, kGroups + 1> groups_;
  Distribution prediction_;
};

}  // namespace silpack::sao
