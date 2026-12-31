#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "core/assistant.h"
#include "core/file_model.h"
#include "core/input/word_state.h"
#include "core/model/byte_network.h"
#include "core/symbols/value_history.h"
#include "files/dickens/english_state.h"
#include "files/dickens/word_forecast.h"

namespace silpack::dickens {

// What the shared model gets to know about English text whose words encodeWords() coded.
class EnglishModel final : public FileModel {
 public:
  explicit EnglishModel(const History& history);

  void next(std::uint8_t byte) override;

  int tableBits() const override { return 19; }
  std::size_t tableWays() const override { return 16; }
  LearningRates learningRates() const override;
  std::vector<Context> apmContexts() const override;
  std::vector<Context> contexts() const override;
  std::vector<MixerContext> firstLayerMixerContexts() const override;
  std::vector<MixerContext> secondLayerMixerContexts() const override;
  std::uint64_t currentUnit() const override { return words_.current(); }
  bool calibrate() const override { return true; }
  std::size_t predictionRole() const override { return wordForecast_.role(); }
  std::size_t byteForecasts() const override { return 5; }
  std::span<const float> byteForecast(std::size_t which) const override {
    if (which == 4) return extra_.probabilities();
    if (which == 3) return active_ ? recall_.probabilities() : std::span<const float>(none_);
    if (which == 2) return wordForecast_.cache();
    return which == 0 ? wordForecast_.probabilities() : bytes_.probabilities();
  }

 private:
  /// What is going on, on a scale from 0 to kSituations - 1: how far into a word we are, and
  /// what kind of byte came last.
  std::size_t situation() const;
  static constexpr std::size_t kSituations = 8 * 5;

  WordState words_;
  EnglishState english_;
  WordForecast wordForecast_;
  WordForecast extra_{true};
  Assistant extraAssistant_;
  ByteNetwork bytes_;
  Assistant assistant_;
  ValueHistory recall_;
  std::array<float, 256> none_{};
  bool active_ = false;
  std::vector<std::uint64_t> clues_;
};

}  // namespace silpack::dickens
