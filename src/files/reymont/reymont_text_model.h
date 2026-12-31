#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "core/assistant.h"
#include "core/input/english_words.h"
#include "core/input/word_state.h"
#include "core/model/replay_network.h"
#include "core/model/text_forecast.h"
#include "core/symbols/value_history.h"
#include "files/reymont/recent_words.h"
#include "files/reymont/word_review.h"

namespace silpack::reymont {

// What the shared model gets to know about the text of the novel.
class ReymontTextModel final : public TextForecast {
 public:
  explicit ReymontTextModel(const History& history) : TextForecast(history, 144) { words_.next(true, '\n'); }

  void next(std::uint8_t byte) override;
  std::vector<Context> apmContexts() const override;

  LearningRates learningRates() const override {
    auto rates = TextForecast::learningRates();
    rates.feedbackFraction = 0.75f;
    rates.normalize = true;
    return rates;
  }
  bool calibrate() const override { return true; }
  // The forecasts have different strengths when a new word starts,
  // after one or two letters and when its ending is taking shape.
  std::size_t predictionRole() const override {
    return 1 + std::min<std::size_t>(forms_.length(), 3);
  }
  std::size_t byteForecasts() const override { return 5; }
  std::span<const float> byteForecast(std::size_t which) const override {
    if (which == 4)
      return historyModel_.probabilities().empty() ? review_.probabilities() : historyModel_.probabilities();
    if (which == 3) return review_.probabilities();
    if (which == 2) return recent_.probabilities();
    return which == 0 ? TextForecast::byteForecast(0) : spellings_.probabilities();
  }
  int tableBitsOf(std::string_view name) const override {
    if (name.starts_with("recent letter") || name == "favorite spelling") return 16;
    return tableBits();
  }
  int tableBits() const override { return 19; }
  std::vector<MixerContext> firstLayerMixerContexts() const override;
  std::vector<MixerContext> secondLayerMixerContexts() const override;
  std::vector<Context> contexts() const override;
  std::uint64_t currentUnit() const override { return words_.current(); }

 private:
  /// Finds out what to tell the network that forecasts spellings.
  void readWord(std::uint8_t byte);

  static constexpr std::uint32_t kWord = 256;
  static constexpr std::uint32_t kEnding = kWord + 16384;
  static constexpr std::uint32_t kStem = kEnding + 4096;
  static constexpr std::uint32_t kStyle = kStem + 8192;
  static constexpr std::uint32_t kTail = kStyle + 16;
  static constexpr std::uint32_t kTokens = kTail + 2048;

  ReplayNetwork<1> review_{
      {.tokenCount = 256, .hiddenSize = 224, .bpttWindow = 96, .outputLearningRate = 0.04f}, 3};
  ValueHistory historyModel_;
  std::vector<std::uint64_t> clues_;
  void recall(std::uint8_t byte);
  WordState words_;
  EnglishWords forms_;
  RecentWords recent_;
  WordReview spellings_{
      {.tokenCount = kTokens, .hiddenSize = 224, .bpttWindow = 64, .outputLearningRate = 0.018f}};
  std::vector<std::uint32_t> hints_;
  std::uint64_t prefix_ = 0;
  std::array<Assistant, 2> assistants_;
  std::uint32_t ending_ = 0;
  std::uint32_t penultimateEnding_ = 0;
  bool dialogue_ = false;
  std::size_t sinceSpeech_ = 0;
  std::size_t favorite_ = 0;
  std::size_t certainty_ = 0;
};

}  // namespace silpack::reymont
