#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "core/coding/bit_predictor.h"
#include "core/contexts/context.h"
#include "core/file_model.h"
#include "core/input/history.h"
#include "core/memory.h"
#include "core/model/mixer_context.h"
#include "core/model/context_predictor.h"
#include "core/model/forecast_calibration.h"
#include "core/model/match_model.h"
#include "core/model/mixer.h"
#include "core/model/mixer_layer.h"
#include "core/model/adaptive_probability_map.h"

namespace silpack {

// The whole model. For each bit:
//
//   1. Every context, and every match model, says what it expects.
//   2. A layer of mixers blends all of that, each mixer in its own way.
//   3. A second layer of mixers blends the results of the first, and is averaged.
//   4. Adaptive probability maps correct the outcome, and a last mixer weighs their opinions.
//
// The contexts and mixers are the ones that every file gets, plus those of the FileModel.
class ContextMixingPredictor final : public BitPredictor {
 public:
  /// The example is learned once before the first coded bit.
  explicit ContextMixingPredictor(const ModelFactory& create, ByteView example = {});
  ContextMixingPredictor(const ContextMixingPredictor&) = delete;
  ContextMixingPredictor& operator=(const ContextMixingPredictor&) = delete;

  FileModel& model() { return *model_; }
  /// Connects identical models when the first has learned the common prefix. The others then have to
  /// continue from it. Only publish between blocks, in stream order, with each worker handling
  /// disjoint tables.
  static void share(std::span<ContextMixingPredictor*> models);
  void publish(std::size_t from, std::size_t by);
  /// Goes on where an identical predictor is now, at the start of a byte. This doesn't include the
  /// FileModel, so the caller has to copy that first.
  void continueFrom(const ContextMixingPredictor& other);
  BitProbability32 p1() const override;
  void update(int bit) override;

 private:
  static constexpr std::size_t kApmCount = 4;

  std::vector<Context> allContexts() const;
  std::vector<Context> matchContexts() const;
  std::vector<MixerContext> firstLayerMixerContexts() const;
  std::vector<MixerContext> secondLayerMixerContexts() const;

  void beginByte();
  void endByte();
  void predict();
  void gatherInputs();
  /// The match model for the longest repeats that expects something, or null if none does.
  const MatchModel* activeMatch() const;
  /// The value of BitPosition::matched for the next bit.
  std::size_t matchedBit(std::uint32_t partialByte) const;
  std::array<std::size_t, kApmCount> apmIndices() const;

  /// How many of the last-bytes contexts have occurred before.
  std::size_t knownLengths() const;
  /// The length of the longest match, on the scale of MatchModel::lengthLevel().
  std::size_t longestMatch() const;
  /// The length of the match in the plain text on a scale from 0 to 4.
  std::size_t plainTextMatch() const;

  /// Roughly how many nanoseconds one thread needs for the first layer.
  std::size_t mixTime() const;

  // What a forecast of FileModel::byteForecast() says about the next byte.
  struct Forecast {
    std::array<float, 257> sums{};  // of the chances of the byte values below each
    float highest = 0.0f;           // the chance of the most likely one
  };
  /// Takes in the forecasts for the next byte.
  void takeForecasts();
  /// The chance that the next bit is 1, by a forecast.
  float forecastP1(const Forecast& forecast) const;
  /// How sure a forecast is of the next byte, on a scale from 0 to kForecastLevels - 1.
  std::size_t forecastLevel(std::size_t which) const;
  static constexpr std::size_t kForecastInputs = 2;
  static constexpr std::size_t kForecastLevels = 12;

  History history_;
  std::unique_ptr<FileModel> model_;
  FileModel::LearningRates rates_;

  std::vector<Context> contexts_;
  std::vector<ContextPredictor> contextPredictors_;  // one for each context
  std::vector<MatchModel> matches_;                  // over all bytes, from short to long
  std::vector<MatchModel> plainTextMatches_;         // over FileModel::plainText(), from long to short

  std::vector<Forecast> forecasts_;

  std::vector<std::optional<std::uint64_t>> contextValues_;  // for the current byte
  AlignedVector<float> inputs_;
  AlignedVector<float> nextInputs_;  // those from the contexts are ready early
  MixerLayer firstLayer_;
  MixerLayer secondLayer_;
  std::vector<Context> apmContexts_;             // of the FileModel
  std::vector<std::uint64_t> apmContextValues_;  // for the current byte
  std::vector<AdaptiveProbabilityMap> apms_;
  std::array<float, Mixer::kLanes> opinions_{};
  Mixer lastMixer_;
  float p_ = 0.5f;

  std::optional<ForecastCalibration> calibration_;
  BitPosition at_;
};

}  // namespace silpack
