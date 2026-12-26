#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/coding/predictor.h"
#include "core/model/context_predictor.h"
#include "core/model/mixer.h"
#include "core/model/refiner.h"

namespace silpack {

// Predicts one kind of symbol: a number below 2^bits, such as "the element of an atom".
// Whoever codes the symbols says what each one may depend on, by passing contexts. This
// is for files that are better described by a series of facts than by a series of bytes.
class SymbolModel {
 public:
  struct Options {
    int bits = 8;              // at most 8
    std::size_t contexts = 1;  // how many contexts come with every symbol
    int tableBits = 16;        // room for the statistics of each context
  };

  explicit SymbolModel(const Options& options);

  int bits() const { return bits_; }
  std::size_t contexts() const { return contexts_.size(); }

  /// Starts the next symbol. The first context should be the most telling simple one: it
  /// also helps to decide which of the others to trust.
  void begin(std::span<const std::uint64_t> contexts);
  /// For each bit of the symbol, highest first.
  Probability p1() const;
  void update(int bit);

 private:
  void predict();
  void end();

  int bits_;
  std::vector<ContextPredictor> contexts_;
  std::vector<float> trust_;
  std::vector<float> inputs_;
  std::vector<Mixer> mixers_;
  std::vector<float> results_;
  Mixer lastMixer_;
  Refiner refiner_;
  float blend_ = 0.0f;
  float p_ = 0.5f;

  std::size_t firstContext_ = 0;  // reduced to a small number
  std::size_t known_ = 0;         // how many contexts have occurred before
  std::uint32_t partial_ = 1;     // the bits of the symbol so far, after a leading 1
  int bitsSeen_ = 0;
};

}  // namespace silpack
