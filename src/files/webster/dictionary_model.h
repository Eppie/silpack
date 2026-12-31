#pragma once

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

#include "core/assistant.h"
#include "core/file_model.h"
#include "files/webster/common_words.h"
#include "files/webster/derivative_forecast.h"
#include "files/webster/entry_state.h"
#include "files/webster/dictionary_forecast.h"
#include "files/webster/grammar_forecast.h"
#include "files/webster/lexical_forecast.h"
#include "files/webster/lexicon.h"
#include "files/webster/word_cooccurrence_predictor.h"
#include "files/webster/word_roles.h"

namespace silpack::webster {

// What the shared model gets to know about the text of the dictionary.
class DictionaryModel final : public FileModel {
 public:
  explicit DictionaryModel(const History& history) : FileModel(history), state_(history) {}

  void use(const Lexicon& words, const CommonWords& common) {
    lexicon_.use(words);
    common_ = &common;
    derivatives_.use(words);
  }
  GruPredictor& spelling() { return bytes_.model().network(); }
  GruPredictor& lexical() { return words_.model().network(); }
  void beginBlock() {
    cooccurrence_.clearAdditions();
    words_.model().beginBlock();
  }
  void import(DictionaryModel& other) {
    if (&other != this) cooccurrence_.import(other.cooccurrence_);
    words_.model().import(other.words_.model());
  }

  /// Becomes a copy of a model that uses the same lexicon.
  void continueFrom(DictionaryModel& other);

  void next(std::uint8_t byte) override;
  bool calibrate() const override { return true; }
  // The dictionary and grammatical forecasts help at different positions.
  // Separate ordinary word beginnings and continuations from tagged text.
  std::size_t predictionRole() const override {
    if (state_.element() == Element::kHeadword) return 8;
    if (state_.inlineElement() != Element::kNone)
      return state_.inlineElement() == Element::kItalic ? 6 : 7;
    if (state_.insideBrackets()) return 5;
    return 1 + std::min<std::size_t>(state_.words().length(), 3);
  }
  std::size_t byteForecasts() const override { return 6; }
  std::span<const float> byteForecast(std::size_t which) const override {
    if (which == 5) return derivatives_.probabilities();
    if (which == 3) return grammar_.probabilities();
    if (which == 4) return lexicon_.probabilities();
    return which == 0   ? bytes_.probabilities()
           : which == 1 ? words_.probabilities()
                        : cooccurrence_.probabilities();
  }

  int tableBits() const override { return 20; }
  std::size_t tableWays() const override { return 8; }
  int tableBitsOf(std::string_view contextName) const override;
  // The text is long and much the same all through, so the mixers can settle down.
  LearningRates learningRates() const override {
    return {.first = 0.0015f,
            .firstLate = 0.0002f,
            .firstHalfway = 1500000.0f,
            .second = 0.0015f,
            .firstSetLate = 0.25f,
            .firstSetHalfway = 100000.0f,
            .apmRate = 0.02f,
            .feedbackFraction = 0.75f,
            .normalize = true};
  }
  std::vector<Context> contexts() const override;
  std::vector<Context> apmContexts() const override;
  std::vector<MixerContext> firstLayerMixerContexts() const override;
  std::vector<MixerContext> secondLayerMixerContexts() const override;
  std::uint64_t currentUnit() const override { return state_.words().current(); }
  const Bytes* plainText() const override { return &state_.plainText(); }
  bool insidePlainText() const override { return true; }

 private:
  const CommonWords* common_ = nullptr;
  LexiconForecast lexicon_;
  DerivativeForecast derivatives_;
  EntryState state_;
  WordCooccurrencePredictor cooccurrence_;
  WordRoles roles_;
  GrammarForecast grammar_;
  DictionaryForecast<SpellingForecast> bytes_;
  DictionaryForecast<LexicalForecast> words_;
  Assistant assistant_;
};

}  // namespace silpack::webster
