#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "core/coding/bit_predictor.h"
#include "core/memory.h"
#include "core/model/prefix_probability_tree.h"
#include "core/model/context_predictor.h"
#include "core/model/forecast_calibration.h"
#include "core/model/adaptive_bit_probability.h"
#include "core/model/log_odds_correction.h"
#include "core/model/mixer.h"
#include "core/model/adaptive_probability_map.h"
#include "core/symbols/candidate_scorer.h"
#include "core/symbols/value_history.h"
#include "core/team.h"

namespace silpack {

// Predicts one kind of symbol of up to 8 bits, like SymbolModel, but takes in much more: many
// contexts, guesses, scored candidates, and a choice of mixer weights. It suits fields that
// make up a large part of a file. Numbers of more than 8 bits take several symbols.
class FieldModel {
 public:
  // A value that is expected for some reason. What is learned is how often a guess is
  // right, separately for each situation.
  struct Guess {
    int value = -1;  // -1 for no guess
    std::uint32_t situation = 0;
    static constexpr std::size_t kSituations = 1024;
  };

  // What a symbol may depend on. There must be equally many of each every time.
  struct Situation {
    /// The first two should be telling simple ones: they also help to refine the result.
    std::initializer_list<std::uint64_t> contexts;
    std::initializer_list<Guess> guesses;
    /// Each picks the weights of a mixer.
    std::initializer_list<std::size_t> sets;
  };

  struct Options {
    std::string_view name;
    int bits = 8;
    std::vector<std::size_t> sets;  // how many different values each of the sets can have
    int tableBits = 18;             // room for the statistics of each context
    /// If the last bits of a symbol are a number that candidates can be given for. It must
    /// outlive the model.
    CandidateScorer* scorer = nullptr;
    /// Whether the candidates apply, given the bits before them after a leading 1. Always, if
    /// null.
    bool (*usesCandidates)(std::uint32_t prefix) = nullptr;
    /// Whether it is worth getting a forecast.
    bool usesForecast = false;
    /// Learn a correction to the forecast from this field's contexts.
    bool correctForecast = false;
  };

  explicit FieldModel(Options options);

  std::string_view name() const { return options_.name; }
  int bits() const { return options_.bits; }

  bool usesForecast() const { return options_.usesForecast; }

  /// `forecast` is the probability of each value according to someone else, or empty. It must
  /// stay as it is until the end of the symbol.
  void begin(const Situation& situation, std::span<const float> forecast = {});
  /// For each bit of the symbol, highest first.
  BitProbability32 p1() const;
  void update(int bit);

 private:
  void allocate(const Situation& situation);
  /// Roughly how many nanoseconds one thread needs for the first mixers.
  std::size_t mixTime() const;
  void updateOthers(int bit);
  void predict();
  /// Writes the inputs that come from the forecast.
  void readForecast(float* inputs) const;
  void correctForecast(float* inputs);
  std::size_t correctionTime() const;
  std::optional<LogOddsCorrection> correction_;
  std::vector<std::uint64_t> clues_;
  ValueHistory values_;
  float corrected_ = 0.5f;
  std::size_t bitSlot(std::size_t set) const { return (set << options_.bits) + partial_; }

  static constexpr std::size_t kApmCount = 3;

  Options options_;
  std::vector<ContextPredictor> contexts_;
  std::vector<AdaptiveBitProbability> guessProbabilities_;
  AlignedVector<float> inputs_;
  AlignedVector<float> nextInputs_;  // those from the contexts are ready early
  std::vector<Mixer> mixers_;
  AlignedVector<float> results_;
  std::vector<Mixer> secondMixers_;
  std::vector<AdaptiveProbabilityMap> apms_;
  AlignedVector<float> opinions_;
  Mixer lastMixer_;
  float p_ = 0.5f;
  std::optional<ForecastCalibration> calibration_;
  float highest_ = 0;

  std::span<const float> forecast_;
  PrefixProbabilityTree forecastTree_;
  std::vector<Guess> guesses_;
  std::vector<AdaptiveBitProbability*> usedGuesses_;
  std::vector<std::size_t> sets_;
  std::array<std::uint64_t, 2> mainContexts_{};
  std::uint32_t partial_ = 1;  // the bits of the symbol so far, after a leading 1
  int bitsSeen_ = 0;
};

}  // namespace silpack
