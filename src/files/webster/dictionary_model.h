#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "core/assistant.h"
#include "core/file_model.h"
#include "files/webster/entry_state.h"
#include "files/webster/forecast.h"
#include "files/webster/grammar_forecast.h"
#include "files/webster/lexical_forecast.h"
#include "files/webster/lexicon.h"
#include "files/webster/topic_forecast.h"
#include "files/webster/word_roles.h"

namespace silpack::webster {

// What the shared model gets to know about the text of the dictionary.
class DictionaryModel final : public FileModel {
 public:
  explicit DictionaryModel(const History& history) : FileModel(history), state_(history) {}

  void use(const Lexicon& words) { lexicon_.use(words); }
  SequenceNetwork& spelling() { return bytes_.model().network(); }
  SequenceNetwork& lexical() { return words_.model().network(); }
  void clearAdditions() { topic_.clearAdditions(); }
  void import(const DictionaryModel& other) { topic_.import(other.topic_); }

  /// Becomes a copy of a model that uses the same lexicon.
  void continueFrom(DictionaryModel& other);

  void next(std::uint8_t byte) override;
  std::size_t byteForecasts() const override { return 5; }
  std::span<const float> byteForecast(std::size_t which) const override {
    if (which == 3) return grammar_.chances();
    if (which == 4) return lexicon_.chances();
    return which == 0 ? bytes_.chances() : which == 1 ? words_.chances() : topic_.chances();
  }

  int tableBits() const override { return 19; }
  std::size_t tableWays() const override { return 4; }
  int tableBitsOf(std::string_view contextName) const override;
  // The text is long and much the same all through, so the mixers can settle down.
  LearningRates learningRates() const override {
    return {.first = 0.0015f,
            .firstLate = 0.0002f,
            .firstHalfway = 1500000.0f,
            .second = 0.0015f,
            .firstSetLate = 0.25f,
            .firstSetHalfway = 100000.0f,
            .refiner = 0.01f};
  }
  std::vector<Context> contexts() const override;
  std::vector<Context> refinerContexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  std::uint64_t currentUnit() const override { return state_.words().current(); }
  const Bytes* plainText() const override { return &state_.plainText(); }
  bool insidePlainText() const override { return true; }

 private:
  LexiconForecast lexicon_;
  EntryState state_;
  TopicForecast topic_;
  WordRoles roles_;
  GrammarForecast grammar_;
  Forecast<SpellingForecast> bytes_;
  Forecast<LexicalForecast> words_;
  Assistant assistant_;
};

}  // namespace silpack::webster
