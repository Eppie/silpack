#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/assistant.h"
#include "core/file_model.h"
#include "core/input/english_words.h"
#include "core/input/letter_match.h"
#include "core/model/word_prefix_predictor.h"
#include "core/model/replay_network.h"
#include "core/symbols/value_history.h"
#include "files/xml/xml_document.h"

namespace silpack::xml {

// What the shared model gets to know about `xml`.
class XmlModel final : public FileModel {
 public:
  explicit XmlModel(const History& history) : FileModel(history), document_(history) {}

  int tableBits() const override { return 19; }
  std::size_t tableWays() const override { return 4; }
  LearningRates learningRates() const override {
    return {.first = 0.0015f,
            .firstLate = 0.00035f,
            .firstHalfway = 1500000.0f,
            .second = 0.002f,
            .firstSetLate = 0.35f,
            .firstSetHalfway = 100000.0f,
            .apmRate = 0.012f,
            .feedbackFraction = 0.75f,
            .normalize = true};
  }

  void next(std::uint8_t byte) override;
  bool calibrate() const override { return true; }
  // Separate word positions in prose from tags and attributes in the
  // same document. The data files do not use the prose forecasts.
  std::size_t predictionRole() const override {
    if (!proseFile()) return 0;
    if (!insideText()) return 5 + part();
    return 1 + std::min<std::size_t>(forms_.length(), 3);
  }
  std::size_t byteForecasts() const override { return 3; }
  std::span<const float> byteForecast(std::size_t which) const override {
    if (!insideText() || !proseFile()) return empty_;
    if (which == 2) return continuations_.probabilities();
    return which ? words_.probabilities() : spelling_.probabilities();
  }
  std::vector<Context> apmContexts() const override;

  std::vector<Context> contexts() const override;
  std::vector<MixerContext> firstLayerMixerContexts() const override;
  std::vector<MixerContext> secondLayerMixerContexts() const override;

  std::uint64_t currentUnit() const override;
  const Bytes* plainText() const override { return &document_.words().plainText(); }
  bool insidePlainText() const override { return insideText(); }

 private:
  bool insideText() const { return document_.part() == XmlDocument::Part::kText; }
  std::size_t part() const { return static_cast<std::size_t>(document_.part()); }
  std::size_t fileKind() const { return static_cast<std::size_t>(document_.tar().fileKind()); }
  std::size_t elementClass() const;
  std::size_t placeInUnit() const;

  // Only the prose, including the brackets at each end of a stretch of text.
  // The next letter often comes from a different edition of the same document.
  void readText(std::uint8_t byte);
  void readWord(std::uint8_t byte);

  // In coded order the two prose groups are the specifications and the plays.
  bool proseFile() const { return fileKind() == 1 || fileKind() == 2; }
  ReplayNetwork<3> spelling_{
      {.tokenCount = 4608, .hiddenSize = 144, .bpttWindow = 96, .outputLearningRate = 0.04f}, 2};
  WordPrefixPredictor words_{
      {.tokenCount = 32768, .hiddenSize = 160, .bpttWindow = 64, .outputLearningRate = 0.04f}};
  Assistant assistant_;
  std::array<float, 256> empty_{};
  void recall();
  silpack::ValueHistory continuations_;
  std::vector<std::uint64_t> clues_;
  XmlDocument document_;
  EnglishWords forms_;
  LetterMatch match_{12, 5};
};

}  // namespace silpack::xml
