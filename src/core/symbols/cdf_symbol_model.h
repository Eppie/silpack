#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <vector>

#include "core/coding/bit_predictor.h"
#include "core/model/context_predictor.h"
#include "core/model/mixer.h"
#include "core/model/adaptive_probability_map.h"

namespace silpack {

// The strict cumulative probability P(X < value) for a discrete symbol X.
class DiscreteDistribution {
 public:
  virtual ~DiscreteDistribution() = default;

  /// From 0 to 1, and never less for a larger value.
  virtual float probabilityBelow(std::int32_t value) const = 0;
};

// Predicts a number below 2^bits, like SymbolModel. In addition to contexts, it takes
// distributions. They suit numbers that measure something: their neighbors are about as likely
// as they are themselves, which contexts would have to learn for each number separately.
//
// The number is coded bit by bit, and each bit halves the range that it can be in. A
// distribution says how likely each half is.
class CdfSymbolModel {
 public:
  struct Options {
    int bits = 8;                  // at most 16
    std::size_t distributions = 1;  // how many come with every number
    std::size_t contexts = 0;      // the same for contexts
    std::size_t sets1 = 1;         // how many different values each of the two sets can have
    std::size_t sets2 = 1;
    int tableBits = 16;            // room for the statistics of each context
  };

  explicit CdfSymbolModel(const Options& options);

  int bits() const { return options_.bits; }

  /// Starts the next number. The two sets describe the situation: each picks the weights of a
  /// mixer. The distributions must stay valid and unchanged until the number is complete.
  void begin(std::initializer_list<const DiscreteDistribution*> distributions,
             std::initializer_list<std::uint64_t> contexts, std::size_t set1 = 0, std::size_t set2 = 0);
  /// For each bit of the number, highest first.
  BitProbability32 p1() const;
  void update(int bit);

 private:
  // The share of a distribution that lies in the current range.
  struct Guide {
    const DiscreteDistribution* distribution = nullptr;
    float belowLow = 0.0f;
    float belowMiddle = 0.0f;
    float belowHigh = 1.0f;
  };

  void beginByte();
  void predict();

  Options options_;
  std::vector<Guide> guides_;
  std::vector<ContextPredictor> predictors_;
  std::vector<std::uint64_t> contexts_;
  std::vector<float> inputs_;
  std::vector<Mixer> mixers_;
  std::vector<float> results_;
  Mixer lastMixer_;
  AdaptiveProbabilityMap apm_;
  float p_ = 0.5f;

  std::size_t set1_ = 0;
  std::size_t set2_ = 0;
  std::uint32_t partial_ = 1;      // the bits of the number so far, after a leading 1
  std::uint32_t partialByte_ = 1;  // the same for the 8 bits that share a context
  int bitsSeen_ = 0;
};

}  // namespace silpack
