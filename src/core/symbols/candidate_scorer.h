#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/model/adaptive_bit_probability.h"

namespace silpack {

// Predicts a number that is probably one of a few candidates, by judging each candidate from
// what is known about it, such as "was used in the last instruction".
//
// A context would have to learn separately for every value what makes it likely. Here
// the caller describes each candidate with features, and what is learned about a feature
// holds for all candidates that have it. The scores of the candidates that agree with the bits
// so far then say how likely the next bit is a 1.
class CandidateScorer {
 public:
  struct Options {
    std::size_t features = 1;       // how many describe each candidate, at most kMaxFeatures
    std::size_t situations = 1;     // in how many the chance is tracked that no candidate is right
    float initialProbability = 1.0f / 16;  // of a candidate with a feature that was never seen before
    int tableBits = 18;
  };
  static constexpr std::size_t kMaxFeatures = 32;

  explicit CandidateScorer(const Options& options);

  /// Describes the next number, of `bits` bits. `features` lists all features of the first
  /// candidate, then those of the second, and so on.
  void describe(std::span<const std::uint32_t> candidates, std::span<const std::uint64_t> features, int bits,
                std::size_t situation = 0);
  /// Starts the number that was described. `key` is another feature of all candidates.
  void begin(std::uint64_t key = 0);
  /// Forgets about the number that was described.
  void skip() { bits_ = bitsLeft_ = 0; }

  int bits() const { return bits_; }
  /// Whether there are bits of the number to come.
  bool isActive() const { return bitsLeft_ > 0; }

  /// How many mixer inputs predict() writes.
  std::size_t inputs() const { return 2 * options_.features + 2; }
  void predict(float* inputs);
  void update(int bit);

 private:
  // How often a candidate with this feature was the right one.
  struct Score {
    std::uint16_t owner = 0;
    std::uint16_t scaledProbability = 0;  // scaled by 2^16
    std::uint8_t count = 0;
  };

  // A second view of the same features. Fit a single distribution over all candidates,
  // so that a feature that says nothing new receives less weight.
  struct Weight {
    float value;
    float squares;
  };
  std::vector<Weight*> used_;
  std::vector<float> sums_;  // of the weights in each group of features, for each candidate
  std::vector<float> probabilities_;
  std::vector<float> errors_;

  std::size_t groups() const;
  std::size_t placeOf(std::size_t feature, std::uint64_t hash) const;
  Score& find(std::size_t feature, std::uint64_t hash);
  bool agrees(std::uint32_t candidate) const;
  void learn();

  Options options_;
  ZeroedArray<Weight> coefficients_;
  std::vector<Score> table_;
  std::vector<AdaptiveBitProbability> missProbabilities_;
  std::vector<AdaptiveBitProbability> reliability_;

  std::vector<std::uint32_t> candidates_;
  std::vector<std::uint64_t> features_;
  std::vector<std::uint64_t> hashes_;
  std::size_t situation_ = 0;
  std::vector<Score*> scores_;
  std::vector<float> weights_;
  std::vector<float> missWeights_;
  std::vector<AdaptiveBitProbability*> usedReliability_;
  std::uint32_t soFar_ = 0;
  int bits_ = 0;
  int bitsLeft_ = 0;
};

}  // namespace silpack
