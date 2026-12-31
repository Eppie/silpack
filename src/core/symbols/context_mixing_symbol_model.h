#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/coding/bit_predictor.h"
#include "core/model/prefix_probability_tree.h"
#include "core/model/context_predictor.h"
#include "core/model/adaptive_bit_probability.h"
#include "core/model/log_odds_correction.h"
#include "core/model/mixer.h"
#include "core/model/adaptive_probability_map.h"

namespace silpack {

// A direct guess at a symbol, such as "the same as in the longest match".
struct Hint {
  std::optional<std::uint32_t> value;
  /// Guesses with the same number are about equally reliable. Less than Hint::kGroups.
  std::size_t group = 0;
  static constexpr std::size_t kGroups = 256;
};

// Predicts a number below 2^bits, like SymbolModel, but with all the machinery that
// ContextMixingPredictor has for bytes: many contexts, guesses, several mixers that each look at a
// different mixer context, and a second layer to blend them.
class ContextMixingSymbolModel {
 public:
  struct Options {
    int bits = 8;              // at most 8
    std::size_t contexts = 1;  // how many come with every symbol
    std::size_t hints = 0;     // the same for hints
    /// For each mixer context, how many values it can have. The first ones should be the most telling.
    std::vector<std::size_t> mixerContextSizes;
    int tableBits = 20;            // room for the statistics of each context
    std::size_t forecasts = 0;     // additional distributions over the possible values
    bool correctForecast = false;  // add a learned correction based on the prefix and extra contexts
    float feedbackFraction = 0.0f;  // fraction of the second layer's error for each first mixer
    bool normalize = false;        // limit the step when several inputs are strong
  };

  explicit ContextMixingSymbolModel(const Options& options);

  int bits() const { return bits_; }

  /// Starts the next symbol. No context means no opinion. The first two contexts should be simple
  /// ones: they also select how the result is corrected in the end.
  /// Each forecast is empty or gives the probability of each value. All spans of
  /// forecasts must be valid until the last bit has been coded.
  void begin(std::span<const std::optional<std::uint64_t>> contexts, std::span<const Hint> hints,
             std::span<const std::size_t> mixerContextIds,
             std::span<const std::span<const float>> forecasts = {},
             std::span<const std::uint64_t> extra = {});
  /// For each bit of the symbol, highest first.
  BitProbability32 p1() const;
  void update(int bit);

 private:
  static constexpr std::size_t kApmCount = 3;
  static constexpr std::size_t kMainMixers = 2;

  struct HintState {
    std::optional<std::uint32_t> value;
    std::size_t group = 0;
    AdaptiveBitProbability* probability = nullptr;
  };

  void predict();
  void correct(const float* forecasts, float* inputs);
  void addHints(float* inputs);
  void updateOthers(int bit);
  /// Which weights a mixer uses for the next bit.
  std::size_t setOf(std::size_t mixer) const;
  std::size_t mainSetOf(std::size_t mixer) const;
  /// Asks for the memory that everything after the contexts needs for the next bit.
  void prefetchOthers();
  std::size_t apmIndex(std::size_t apm) const;
  /// Roughly how many nanoseconds one thread needs for the first mixers.
  std::size_t mixTime() const;
  std::size_t correctionTime() const;

  std::optional<LogOddsCorrection> correction_;
  std::vector<std::uint64_t> clues_;
  float corrected_ = 0.5f;

  int bits_;
  std::vector<ContextPredictor> contexts_;
  std::vector<HintState> hints_;
  std::vector<AdaptiveBitProbability> hintProbabilities_;  // by hint, group, and position
  AlignedVector<float> inputs_;
  AlignedVector<float> nextInputs_;  // those from the contexts are ready early
  std::span<const std::span<const float>> forecasts_;
  std::vector<PrefixProbabilityTree> forecastTrees_;

  std::vector<Mixer> mixers_;
  std::vector<std::size_t> mixerContextIds_;
  std::vector<float> results_;
  std::vector<Mixer> mainMixers_;
  std::vector<AdaptiveProbabilityMap> apms_;
  std::array<std::size_t, kApmCount> apmContexts_{};
  std::array<float, Mixer::kLanes> opinions_{};
  Mixer lastMixer_;
  float p_ = 0.5f;
  float feedbackFraction_;
  bool normalize_;

  std::size_t known_ = 0;      // how many contexts have occurred before
  std::uint32_t partial_ = 1;  // the bits of the symbol so far, after a leading 1
  int bitsSeen_ = 0;
};

}  // namespace silpack
